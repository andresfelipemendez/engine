# 02a · Describe a live block without exposing its index

Finish [the planner](01a-copy-plan-tutorial.md) and [the byte-zero index](02-memory-index-tutorial.md). This test changes where `Game` starts without changing where `hp` sits inside `Game`. The engine will supply both pieces of information. The planner will still use only `EngineLayout`.

## 1. Combine live placement with a field table

In `memorymigration/memory/memory.h`, declare this function inside the C linkage guards. Its caller owns `region`, so the returned `EngineLayout.regions` can point to it without referring to a local variable that disappears on return. Keep `region` and the field table alive until planning finishes.

`memorymigration/memory/memory.h`

```c
// ... (inside the C linkage guards, after build_copy_plan)

bool describe_game(MemoryBlock block, const FieldLayout *fields,
                   uint32_t count, RegionLayout *region, EngineLayout *layout);

// ... (keep the closing C linkage and header guards)
```

## 2. Describe one initialized fixture

In `memorymigration/memory/memory.c`, add `describe_game` with the declared signature. Cast the five parameters to `void` and return `false` for now. Append these fixture declarations and first test to `memorymigration/memory_test/test.cpp`:

`memorymigration/memory_test/test.cpp`

```cpp
// ... (your existing MemoryIndex tests)

typedef struct { int32_t hp; } LiveGame;
typedef struct { Memory index; int32_t engine[1]; LiveGame game; } LiveV1;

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

**Red:** Build and run `LiveLayout.DescribesOneGame`. It stops at `ASSERT_TRUE` because the stub returns `false`.

**Green:** Replace the stub with the implementation below. For this first run, change only the `.offset = game->offset` initializer to `.offset = sizeof(Memory) + sizeof(int32_t)`: that's where this specific x64 fixture places `Game`. You are deliberately assuming one placement until the next test proves that assumption wrong.

This is an **engine-side** helper for already initialized blocks, not a new operation the host performs on arbitrary bytes.

`memorymigration/memory/memory.c`

```c
// ... (keep the planner and fits; replace the describe_game stub)

bool describe_game(MemoryBlock block, const FieldLayout *fields,
                   uint32_t count, RegionLayout *region, EngineLayout *layout)
{
    if (!block.base || block.capacity < sizeof(Memory)) {
        return false;
    }
    const Memory *index = (const Memory *)block.base;
    const Region *game = &index->regions[REGION_GAME];
    if (game->offset < sizeof(Memory) ||
        !fits(game->offset, game->size, block.capacity)) {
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

This fixture describes only `Game`. The block alignment of `1` is a placeholder for this already allocated fixture, not an allocation request for a real DLL. `fits` is the private helper from Step 01a. The generic planner doesn't use typed loads and doesn't need the alignment columns to compute byte offsets.

Run `DescribesOneGame` again. Expect one pass.

## 3. Move the region, not the field

Append to `memorymigration/memory_test/test.cpp`. These fixture structs stand in for two engine builds. The setup writes the index directly so the test isolates placement from the allocator. The descriptor passed to the planner is identical in shape for both builds, but its region offset differs.

`memorymigration/memory_test/test.cpp`

```cpp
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

**Red:** Run `LiveLayout.FindsHpAfterGameMoves`. The region offsets compare equal because the engine reported the same fixed offset for both blocks. **Green:** Restore `.offset = game->offset` in `describe_game`. Rebuild and run `LiveLayout`: both tests pass. The host did not change at all; it already uses the offsets supplied by the engine.

Next: [03 · Arena allocation](03-arena-tutorial.md). In [05 · Code generation](05-c-codegen-tutorial.md), the generator supplies the field table; live region placement still comes from this build's index.
