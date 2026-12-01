# 02a · Describe a live block without exposing its index

> [!info] What you'll accomplish
> 📦 **Build** two test memory blocks where `Game` starts at different byte offsets.
>
> 📏 **Describe** where `Game` starts in the block and where `hp` starts inside `Game`.
>
> ➡️ **Move** `hp` with the existing copy planner without letting the planner read the `Memory` index.

Finish [the planner](01a-copy-plan-tutorial.md) and [the byte-zero index](02-memory-index-tutorial.md) first. Open `memorymigration/memorymigration.slnx` from the repository root and use **Debug | x64**.

**Where this fits in migration.** The planner can already use two descriptions, and the engine can already find its regions. Connect them without teaching the host to read the engine's private index: pair this instance's region offset with the declared offsets of its fields. Step 06 uses this same split when preparing a snapshot of each initialized DLL's block.

Suppose you add one four-byte slot to `Engine`. `Game` sits right after it, so `Game` moves four bytes later in the block. You haven't edited `LiveGame` at all. **Which offset changes: the offset of `Game` from the block base, or the offset of `hp` from the start of `Game`?** Make a prediction before looking at the grid.

![The source Game starts at 0x44. The destination Game starts at 0x48 because Engine grew by four bytes. In both, hp starts at offset zero within Game.](diagrams/live-game-offset.svg)

In the source, block byte `0x44` starts `hp`. In the destination, that same offset lands on the extra `Engine` slot. The test will put `99` there. If the copy uses the source offset for both blocks, it overwrites `99` and never reaches the destination `hp`. That is why the test checks **both** values. To make the copy work, the engine reports the live `Game` offset for each block. The planner adds the same field-relative `hp` offset to each, without reading either block's index.

## 1. Combine live placement with a field table

In `memorymigration/memory/memory.h`, declare this function inside the C linkage guards. This is an **in-process fixture**, not the DLL ABI. Its caller owns `region` and the field rows in these tests, and their name literals stay loaded. Keep all of that storage alive until planning finishes. The goal here is to separate live placement from field offsets before adding the ownership contract.

```c file:memorymigration/memory/memory.h
// ... (inside the C linkage guards, after build_copy_plan)

bool describe_game(MemoryBlock block, const FieldLayout *fields,
                   uint32_t count, RegionLayout *region, EngineLayout *layout);

// ... (keep the closing C linkage and header guards)
```

## 2. Describe one initialized fixture

In `memorymigration/memory/memory.c`, add `describe_game` with the declared signature, or temporarily replace its body if you started from the checkout that already defines it. Cast the five parameters to `void` and return `false` for now. In `test.cpp`, replace any existing `LiveLayout` fixture and test blocks rather than adding a second set; leave the other suites intact.

`LiveV1` is a **test fixture, not the real engine state**. It gives the test a single C-style struct to view as a `MemoryBlock`, without changing `memory_init` or manually placing bytes. The fixture lives in `test.cpp` because Google Test uses C++; its layout and use here are the same plain structs and offsets we use in the C library:

- `index` is the same `Memory` header from Step 02. It sits at byte zero so `describe_game` can read the `REGION_GAME` slot.
- `engine[1]` is a placeholder for the bytes before `Game`. This test never reads its value. In `LiveV2`, you'll make the placeholder bigger to push `Game` later in the block.
- `game` is the payload you care about. Its `hp` field stays at the same offset **inside `LiveGame`** in both versions.

On the x64 fixture, the 64-byte index plus the four-byte placeholder puts `Game` at byte `68` (`0x44`). `hp` is at offset `0` within `Game`. The test uses `offsetof(LiveV1, game)` to record the actual compiler-measured placement; `describe_game` will eventually read that placement from the index, not know about `LiveV1`.

Append the fixture declarations and first test to `memorymigration/memory_test/test.cpp`:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing MemoryIndex tests)

typedef struct { int32_t hp; } LiveGame;
typedef struct {
    Memory index;
    int32_t engine[1]; // Placeholder to make Game's starting offset move in V2.
    LiveGame game;
} LiveV1;

TEST(LiveLayout, DescribesOneGame)
{
    LiveV1 fixture = {0};
    fixture.index.regions[REGION_GAME].offset = offsetof(LiveV1, game);
    fixture.index.regions[REGION_GAME].size = sizeof(LiveGame);
    MemoryBlock block = {
        .base = (unsigned char *)&fixture, .capacity = sizeof(fixture),
    };
    const FieldLayout hp = {
        .name = "hp", .kind = STORAGE_I32, .offset = offsetof(LiveGame, hp),
        .size = sizeof(int32_t), .alignment = alignof(int32_t),
    };
    RegionLayout region = {0};
    EngineLayout layout = {0};
    ASSERT_TRUE(describe_game(block, &hp, 1, &region, &layout));
    ASSERT_EQ(1u, layout.region_count);
    ASSERT_EQ(&region, layout.regions);
    EXPECT_EQ(offsetof(LiveV1, game), region.offset);
    EXPECT_EQ(&hp, region.fields);
}
```

> [!failure] Red
> Build and run `LiveLayout.DescribesOneGame`. It stops at `ASSERT_TRUE` because the stub returns `false`.

> [!success] Green
> Replace the stub with the implementation below. For this first run, change only the `.offset = game->offset` initializer to `.offset = sizeof(Memory) + sizeof(int32_t)`: that's where this specific x64 fixture places `Game`. You are deliberately assuming one placement until the next test proves that assumption wrong.

Replace the stub in `memorymigration/memory/memory.c`. This is an **engine-side** helper for already initialized blocks, not a new operation the host performs on arbitrary bytes.

```c file:memorymigration/memory/memory.c
// ... (keep the planner and range_fits; replace the describe_game stub)

bool describe_game(MemoryBlock block, const FieldLayout *fields,
                   uint32_t count, RegionLayout *region, EngineLayout *layout)
{
    if (!block.base || block.capacity < sizeof(Memory)) {
        return false;
    }
    const Memory *index = (const Memory *)block.base;
    const Region *game = &index->regions[REGION_GAME];
    if (game->offset < sizeof(Memory) ||
        !range_fits(game->offset, game->size, block.capacity)) {
        return false;
    }

    /* Placement comes from this instance; field offsets come from its type. */
    *region = (RegionLayout){
        .name = "Game",
        .field_count = count,
        .offset = game->offset,
        .size = game->size,
        .alignment = sizeof(int32_t),
        .fields = fields,
    };
    *layout = (EngineLayout){
        .block_size = block.capacity,
        .block_alignment = 1,
        .region_count = 1,
        .regions = region,
    };
    return true;
}
```

This fixture describes only `Game`. The block alignment of `1` is a placeholder for this already allocated fixture, not an allocation request for a real DLL. `range_fits` is the unsigned range check from [Step 01a §3.1](01a-copy-plan-tutorial.md#3.%20Refuse%20a%20description%20that%20points%20outside%20its%20own%20memory). If you kept the older private `fits` for `describe_game`, remove it once no callers remain. The generic planner doesn't use typed loads and doesn't need the alignment columns to compute byte offsets.

Run `DescribesOneGame` again. Expect one pass.

## 3. Move the region, not the field

Append to `memorymigration/memory_test/test.cpp`. These fixture structs stand in for two engine builds. The setup writes the index directly so the test isolates placement from the allocator. The descriptor passed to the planner is identical in shape for both builds, but its region offset differs.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing LiveV1 fixture and LiveLayout.DescribesOneGame test)

typedef struct { Memory index; int32_t engine[2]; LiveGame game; } LiveV2;

TEST(LiveLayout, FindsHpAfterGameMoves)
{
    LiveV1 source_block = {0};
    LiveV2 destination_block = {0};
    source_block.game.hp = 37;
    destination_block.engine[1] = 99;  /* A stale offset would hit this value. */
    source_block.index.regions[REGION_GAME].offset = offsetof(LiveV1, game);
    source_block.index.regions[REGION_GAME].size = sizeof(LiveGame);
    destination_block.index.regions[REGION_GAME].offset = offsetof(LiveV2, game);
    destination_block.index.regions[REGION_GAME].size = sizeof(LiveGame);
    const MemoryBlock source = {
        .base = (unsigned char *)&source_block,
        .capacity = sizeof(source_block),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_block,
        .capacity = sizeof(destination_block),
    };
    const FieldLayout hp = {
        .name = "hp",
        .kind = STORAGE_I32,
        .offset = offsetof(LiveGame, hp),
        .size = sizeof(int32_t),
        .alignment = alignof(int32_t),
    };
    RegionLayout source_region = {0}, destination_region = {0};
    EngineLayout source_layout = {0}, destination_layout = {0};
    ASSERT_TRUE(describe_game(source, &hp, 1, &source_region, &source_layout));
    ASSERT_TRUE(describe_game(destination, &hp, 1, &destination_region, &destination_layout));
    ASSERT_NE(source_region.offset, destination_region.offset);

    /* From here until verification, use only descriptors and byte views. */
    CopyOp op = {0};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source_layout, &destination_layout, &op, 1, &count));
    ASSERT_EQ(1u, count);
    const uint64_t expected_source_offset = source_region.offset + hp.offset;
    const uint64_t expected_destination_offset = destination_region.offset + hp.offset;
    EXPECT_EQ(expected_source_offset, op.src_offset);
    EXPECT_EQ(expected_destination_offset, op.dest_offset);
    ASSERT_TRUE(copy_field(&source, &destination, op));
    EXPECT_EQ(37, destination_block.game.hp);
    EXPECT_EQ(99, destination_block.engine[1]);
}
```

> [!failure] Red
> Run `LiveLayout.FindsHpAfterGameMoves`. The region offsets compare equal because the engine reported the same fixed offset for both blocks.

> [!success] Green
> Restore `.offset = game->offset` in `describe_game`. Rebuild and run `LiveLayout`: both tests pass. The host did not change at all; it already uses the offsets supplied by the engine.

**Predict, then verify.** In the `LiveV2` fixture, grow `engine[2]` to `engine[3]`. Before running `LiveLayout.FindsHpAfterGameMoves`, predict which value changes: the destination region moves another `sizeof(int32_t)` bytes, but the `hp` offset inside `LiveGame` stays the same. The existing `offsetof`-based setup should let `hp` reach `37` and leave the `99` sentinel intact. Restore the fixture afterward.

Next: [03 · Arena allocation](03-arena-tutorial.md). In [05 · Code generation](05-c-codegen-tutorial.md), the generator supplies the field table; live placement still comes from the index. At the [DLL boundary](06-dll-migration-tutorial.md), don't export this borrowing helper. Use its offset calculation internally, then use the size query and copy the complete description into the host's arena. If the fill returns `false`, read the caller's inline `Error.message` and don't use the layout.
