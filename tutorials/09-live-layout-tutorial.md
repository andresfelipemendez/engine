# 09 · Describe a live block without exposing its index

> [!info] What you'll accomplish
> 📦 **Build** two test memory blocks where `Game` starts at different byte offsets.
>
> 📏 **Describe** where `Game` starts in the block and where `hp` starts inside `Game`.
>
> ➡️ **Move** `hp` with the existing copy planner without letting the planner read the `Memory` index.
>
> 🛡️ **Refuse** a missing or undersized block and a `Game` entry that points into the index or past the block.

**Prerequisites.** Finish [the planner](07-copy-plan-tutorial.md) and [the byte-zero index](08-memory-index-tutorial.md) first: `out\memory_test.exe --filter=Memory*` (POSIX: `out/memory_test '--filter=Memory*'`) passes 5 tests. Run commands from the repository root, as in every lesson since 00. Tests go in `memorymigration/memory_test/memory_test.c`, the code in `memorymigration/memory/memory.h` and `memory.c`; the builder already compiles all three. This lesson uses `range_fits`, `build_copy_plan`, `copy_field`, and the `I32_ALIGNMENT` probe from [Lesson 07 §1](07-copy-plan-tutorial.md).

**Where this fits in migration.** The planner can already use two descriptions, and the engine can already find its regions. Connect them without teaching the host to read the engine's private index: pair this instance's region offset with the declared offsets of its fields. Lesson 14 uses this same split when preparing a snapshot of each initialized DLL's block.

> [!tip] Porting from the Google Test version
> If you finished this lesson under Google Test, `test.cpp` has `LiveGame`, `LiveV1`, `LiveV2`, `LiveLayout.DescribesOneGame`, and `LiveLayout.FindsHpAfterGameMoves`, and your `describe_game` already has every guard, combined into two `if` statements over a private `fits` helper.
>
> 1. **Cut** the three fixture typedefs and both tests from `test.cpp` into `memory_test.c`, after `MemoryIndex.FindsGameInFixedSlot`. `TEST` becomes `UTEST`. The fixtures are plain structs on the stack, so no arena is needed.
> 2. Replace each `.alignment = alignof(int32_t)` with `.alignment = I32_ALIGNMENT`: `alignof` is C++11 and C11, not C99. Replace `ASSERT_EQ(&region, layout.regions)` and `EXPECT_EQ(&hp, region.fields)` with `ASSERT_TRUE(layout.regions == &region)` and `EXPECT_TRUE(region.fields == &hp)`, as §2 shows: compare pointers with `==` and check the result is true.
> 3. In `memory.h`, the `describe_game` declaration stays; the `extern "C"` guards around it are gone since Lesson 05.
> 4. **Retire `fits`.** It takes an `int64_t` offset, which is the clang `comparison of integers of different signs` warning (MSVC C4018) you've seen since Lesson 05. Switch `describe_game` to Lesson 07's public `range_fits` as in §4.4, then delete `fits`; nothing else calls it now.
> 5. **Add the four §4 tests.** They pass on their first run because your guards already exist. Split the compound conditions into one `if` per guard, in §4's final order, then check each test can fail: delete one guard at a time (for the null guard, change its `return false;` to `return true;` instead, since deleting it would dereference null), watch its test go red, and restore it. §4's mutation note explains why the capacity check alone shows no red.
>
> Run `out\memory_test.exe --filter=LiveLayout.*` (POSIX: `out/memory_test '--filter=LiveLayout.*'`). Expect `[  PASSED  ] 6 tests.` and no warnings in the compile lines.

Suppose you add one four-byte slot to `Engine`. `Game` sits right after it, so `Game` moves four bytes later in the block. You haven't edited `LiveGame` at all. **Which offset changes: the offset of `Game` from the block base, or the offset of `hp` from the start of `Game`?** Make a prediction before looking at the grid.

![The source Game starts at 0x44. The destination Game starts at 0x48 because Engine grew by four bytes. In both, hp starts at offset zero within Game.](diagrams/live-game-offset.svg)

In the source, block byte `0x44` starts `hp`. In the destination, that same offset lands on the extra `Engine` slot. The test will put `99` there. If the copy uses the source offset for both blocks, it overwrites `99` and never reaches the destination `hp`. That is why the test checks **both** values. To make the copy work, the engine reports the live `Game` offset for each block. The planner adds the same field-relative `hp` offset to each, without reading either block's index.

## 1. Combine live placement with a field table

In `memorymigration/memory/memory.h`, declare this function after `build_copy_plan`, before `#endif`. This is an **in-process fixture**, not the DLL ABI. Its caller owns `region` and the field rows in these tests, and their name literals stay loaded. Keep all of that storage alive until planning finishes. The goal here is to separate live placement from field offsets before adding the ownership contract.

```c file:memorymigration/memory/memory.h
// ... (existing declarations through build_copy_plan)

bool describe_game(MemoryBlock block, const FieldLayout *fields,
                   uint32_t count, RegionLayout *region, EngineLayout *layout);

#endif
```

## 2. Describe one initialized fixture

In `memorymigration/memory/memory.c`, add `describe_game` with the declared signature, or temporarily replace its body if you started from the checkout that already defines it. Cast the five parameters to `void` and return `false` for now. If `memory_test.c` already has `LiveLayout` fixtures and tests, replace them rather than adding a second set; leave the other sets intact.

`LiveV1` is a **test fixture, not the real engine state**. It gives the test a single plain struct to view as a `MemoryBlock`, without changing `memory_init` or manually placing bytes. The fixture lives in `memory_test.c` because only the tests need it. It's small and has a known layout, so it stays on the stack; the shared test arena is for blocks whose size the test chooses at run time:

- `index` is the same `Memory` header from Lesson 08. It sits at byte zero so `describe_game` can read the `REGION_GAME` slot.
- `engine[1]` is a placeholder for the bytes before `Game`. This test never reads its value. In `LiveV2`, you'll make the placeholder bigger to push `Game` later in the block.
- `game` is the payload you care about. Its `hp` field stays at the same offset **inside `LiveGame`** in both versions.

On a 64-bit target (x64 or ARM64), the 64-byte index plus the four-byte placeholder puts `Game` at byte `68` (`0x44`). `hp` is at offset `0` within `Game`. The test uses `offsetof(LiveV1, game)` to record the actual compiler-measured placement; `describe_game` will eventually read that placement from the index, not know about `LiveV1`.

Append the fixture declarations and first test to `memorymigration/memory_test/memory_test.c`:

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing MemoryIndex tests)

typedef struct { int32_t hp; } LiveGame;
typedef struct {
    Memory index;
    int32_t engine[1]; /* Placeholder to make Game's starting offset move in V2. */
    LiveGame game;
} LiveV1;

UTEST(LiveLayout, DescribesOneGame)
{
    LiveV1 fixture = {0};
    fixture.index.regions[REGION_GAME].offset = offsetof(LiveV1, game);
    fixture.index.regions[REGION_GAME].size = sizeof(LiveGame);
    MemoryBlock block = {
        .base = (unsigned char *)&fixture, .capacity = sizeof(fixture),
    };
    const FieldLayout hp = {
        .name = "hp", .kind = STORAGE_I32, .offset = offsetof(LiveGame, hp),
        .size = sizeof(int32_t), .alignment = I32_ALIGNMENT,
    };
    RegionLayout region = {0};
    EngineLayout layout = {0};
    ASSERT_TRUE(describe_game(block, &hp, 1, &region, &layout));
    ASSERT_EQ(1u, layout.region_count);
    /* Pointers: compare with ==, then check the result. */
    ASSERT_TRUE(layout.regions == &region);
    EXPECT_EQ(offsetof(LiveV1, game), region.offset);
    EXPECT_TRUE(region.fields == &hp);
}
```

`I32_ALIGNMENT` is Lesson 07's C99 stand-in for `alignof(int32_t)`: the `offsetof` of an `int32_t` placed after one `char` in a probe struct. C99 has no `alignof` keyword (C11 spells it `_Alignof`).

> [!failure] Red
> Run `build.exe` (POSIX: `./build`), or just `out\memory_test.exe --filter=LiveLayout.*` after a build. `LiveLayout.DescribesOneGame` stops at the first `ASSERT_TRUE` because the stub returns `false` (clang: `Expected : true`, `Actual : false`).

> [!success] Green
> Replace the stub with a fake. Fill in both descriptors, but hard-code the `Game` offset where this fixture puts it on a 64-bit target, `sizeof(Memory) + sizeof(int32_t)` = 68, instead of reading the index. You are deliberately assuming one placement until the next test proves that assumption wrong. The fake reads none of the block's bytes, so it needs no guards yet; §4 adds each one with its own test.

Replace the stub in `memorymigration/memory/memory.c`. This is an **engine-side** helper for already initialized blocks, not a new operation the host performs on arbitrary bytes.

```c file:memorymigration/memory/memory.c
// ... (keep the planner and range_fits; replace the describe_game stub)

bool describe_game(MemoryBlock block, const FieldLayout *fields,
                   uint32_t count, RegionLayout *region, EngineLayout *layout)
{
    /* Fake: LiveV1 puts Game after the 64-byte index and one int32_t on a 64-bit target. */
    *region = (RegionLayout){
        .name = "Game",
        .field_count = count,
        .offset = sizeof(Memory) + sizeof(int32_t),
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

This fixture describes only `Game`. The block alignment of `1` is a placeholder for this already allocated fixture, not an allocation request for a real DLL. The generic planner doesn't use typed loads and doesn't need the alignment columns to compute byte offsets.

Run `build.exe` again: `DescribesOneGame` passes.

## 3. Move the region, not the field

Append to `memorymigration/memory_test/memory_test.c`. These fixture structs stand in for two engine builds. The setup writes the index directly so the test isolates placement from the allocator. The descriptor passed to the planner is identical in shape for both builds, but its region offset differs.

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing LiveV1 fixture and LiveLayout.DescribesOneGame test)

typedef struct { Memory index; int32_t engine[2]; LiveGame game; } LiveV2;

UTEST(LiveLayout, FindsHpAfterGameMoves)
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
        .alignment = I32_ALIGNMENT,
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
> Run `build.exe`. `LiveLayout.FindsHpAfterGameMoves` stops at `ASSERT_NE`: the region offsets compare equal because the engine reported the same fixed offset for both blocks (clang: `Expected : (source_region.offset) != (destination_region.offset)`, `Actual : 68 vs 68`; MSVC prints only the file and line, see [Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)).

> [!success] Green
> Replace the fake offset with a read of this block's index. Take the size from the same slot. Run `build.exe`: both `LiveLayout` tests pass. The host did not change at all; it already uses the offsets supplied by the engine.

```c file:memorymigration/memory/memory.c
bool describe_game(MemoryBlock block, const FieldLayout *fields,
                   uint32_t count, RegionLayout *region, EngineLayout *layout)
{
    const Memory *index = (const Memory *)block.base;
    const Region *game = &index->regions[REGION_GAME];

    /* Placement comes from this instance; field offsets come from its type. */
    *region = (RegionLayout){
        .name = "Game",
        .field_count = count,
        .offset = game->offset,
        .size = game->size,
        .alignment = sizeof(int32_t),
        .fields = fields,
    };
    // ... (keep the *layout assignment and return true)
}
```

**Predict, then verify.** In the `LiveV2` fixture, grow `engine[2]` to `engine[3]`. Before running `LiveLayout.FindsHpAfterGameMoves`, predict which value changes: the destination region moves another `sizeof(int32_t)` bytes, but the `hp` offset inside `LiveGame` stays the same. The existing `offsetof`-based setup should let `hp` reach `37` and leave the `99` sentinel intact. Restore the fixture afterward.

## 4. Refuse an index entry you can't describe

`describe_game` now trusts the block completely: it reads the index from whatever `block.base` points at and reports whatever `Game` entry it finds there. Four inputs make that wrong or unsafe. Add one guard per test, in the order the code checks them: no block, a block too small for the index, a `Game` entry inside the index, and a `Game` entry that runs past the block.

Each rejection test backs its block with a whole `LiveV1`, so the code from the previous step reads only real storage and the red is a returned `true`, not a crash. The tests pass no field rows (`NULL`, `0`): `describe_game` copies that pointer and count without reading them. Append the tests one at a time after `LiveLayout.FindsHpAfterGameMoves`.

### 4.1 No block

Reading through a null `block.base` is undefined behavior, not a failing assertion. As in [Lesson 05 §3](05-memory-init-tutorial.md#3.%20Reject%20a%20null%20address%20before%20writing), first add a temporary branch at the top of `describe_game` so the next test can **fail safely**: `if (block.base == NULL) { return true; }`.

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing LiveLayout.FindsHpAfterGameMoves test)

UTEST(LiveLayout, RejectsANullBlock)
{
    const MemoryBlock block = { .base = NULL, .capacity = sizeof(LiveV1) };
    RegionLayout region = {0};
    EngineLayout layout = {0};
    EXPECT_FALSE(describe_game(block, NULL, 0, &region, &layout));
}
```

> [!failure] Red
> `RejectsANullBlock` reports `true` from the temporary branch (clang: `Expected : false`, `Actual : true`).

> [!success] Green
> Change that branch to `return false;`.

### 4.2 A block smaller than the index

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing LiveLayout.RejectsANullBlock test)

UTEST(LiveLayout, RejectsABlockSmallerThanTheIndex)
{
    LiveV1 fixture = {0};
    fixture.index.regions[REGION_GAME].offset = offsetof(LiveV1, game);
    fixture.index.regions[REGION_GAME].size = sizeof(LiveGame);
    /* The whole LiveV1 exists; only the advertised capacity cuts into the index. */
    const MemoryBlock block = {
        .base = (unsigned char *)&fixture,
        .capacity = sizeof(Memory) - 1,
    };
    RegionLayout region = {0};
    EngineLayout layout = {0};
    EXPECT_FALSE(describe_game(block, NULL, 0, &region, &layout));
}
```

> [!failure] Red
> `true`. The code reads a `Memory` that the caller says isn't all there.

> [!success] Green
> Right after the null check, before the cast to `const Memory *`:

```c file:memorymigration/memory/memory.c
    /* Check before reading the index: it must lie inside the caller's block. */
    if (block.capacity < sizeof(Memory)) {
        return false;
    }
```

### 4.3 A `Game` entry inside the index

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing LiveLayout.RejectsABlockSmallerThanTheIndex test)

UTEST(LiveLayout, RejectsGameInsideTheIndex)
{
    LiveV1 fixture = {0};
    /* Offset 0 would describe the index's own bytes as Game. */
    fixture.index.regions[REGION_GAME].offset = 0;
    fixture.index.regions[REGION_GAME].size = sizeof(LiveGame);
    const MemoryBlock block = {
        .base = (unsigned char *)&fixture,
        .capacity = sizeof(fixture),
    };
    RegionLayout region = {0};
    EngineLayout layout = {0};
    EXPECT_FALSE(describe_game(block, NULL, 0, &region, &layout));
}
```

> [!failure] Red
> `true`. Bytes `0`–`3` are inside the block, so nothing objects, but a host copying `hp` there would overwrite the index's first cursor.

> [!success] Green
> After reading `game`, before filling `*region`:

```c file:memorymigration/memory/memory.c
    /* Game must start after the index, never inside it. */
    if (game->offset < sizeof(Memory)) {
        return false;
    }
```

### 4.4 A `Game` entry past the block

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing LiveLayout.RejectsGameInsideTheIndex test)

UTEST(LiveLayout, RejectsGamePastTheBlock)
{
    LiveV1 fixture = {0};
    /* Starts exactly at the block's end: no bytes left for hp. */
    fixture.index.regions[REGION_GAME].offset = sizeof(LiveV1);
    fixture.index.regions[REGION_GAME].size = sizeof(LiveGame);
    const MemoryBlock block = {
        .base = (unsigned char *)&fixture,
        .capacity = sizeof(fixture),
    };
    RegionLayout region = {0};
    EngineLayout layout = {0};
    EXPECT_FALSE(describe_game(block, NULL, 0, &region, &layout));
}
```

> [!failure] Red
> `true`. Offset `72` is past the index, so §4.3's check passes, but `72 + 4` runs four bytes past a 72-byte block.

> [!success] Green
> After the §4.3 check, reuse `range_fits`, the unsigned range check from [Lesson 07 §3.1](07-copy-plan-tutorial.md#3.1%20%60range_fits%60%3A%20is%20%60%5Boffset,%20offset%20+%20size%29%60%20inside%20%60%5B0,%20limit%29%60%3F). If you kept the older private `fits` for `describe_game`, remove it once no callers remain; its signed offset was the source of clang's sign-compare warning.

```c file:memorymigration/memory/memory.c
    if (!range_fits(game->offset, game->size, block.capacity)) {
        return false;
    }
```

Run `out\memory_test.exe --filter=LiveLayout.*` (POSIX: `out/memory_test '--filter=LiveLayout.*'`): expect `[  PASSED  ] 6 tests.` The guarded function now reads:

```c file:memorymigration/memory/memory.c
bool describe_game(MemoryBlock block, const FieldLayout *fields,
                   uint32_t count, RegionLayout *region, EngineLayout *layout)
{
    if (block.base == NULL) {
        return false;
    }
    /* Check before reading the index: it must lie inside the caller's block. */
    if (block.capacity < sizeof(Memory)) {
        return false;
    }
    const Memory *index = (const Memory *)block.base;
    const Region *game = &index->regions[REGION_GAME];
    /* Game must start after the index, never inside it. */
    if (game->offset < sizeof(Memory)) {
        return false;
    }
    if (!range_fits(game->offset, game->size, block.capacity)) {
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

**Common failure.** A §4 test crashes instead of failing: the guard it needs reads the index before an earlier guard ran. Keep the order shown, null check first, capacity check before the cast.

**Mutation check.** Delete the capacity check from §4.2 and rerun `LiveLayout.*`. All six still pass: with a capacity below 64, any `Game` offset either lands inside the index (§4.3) or starts past the block (§4.4). Restore it anyway. It is the check that keeps the read of `index` inside the caller's block, and an out-of-bounds read is something no assertion can observe safely.

## What you proved

- The engine reports where `Game` lives in this block; the planner adds the field's offset inside `Game` without reading the index. When `Game` moved, `hp` still arrived and the `99` sentinel survived.
- `describe_game` refuses a null block, a block smaller than the index, and a `Game` entry inside the index or past the block, one test per guard.

What you haven't proved: the field table is still hand-written in the test. In [13 · Code generation](13-c-codegen-tutorial.md), the generator supplies the field table; live placement still comes from the index. At the [DLL boundary](14-dll-migration-tutorial.md), don't export this borrowing helper. Use its offset calculation internally, then use the size query and copy the complete description into the host's arena. If the fill returns `false`, read the caller's inline `Error.message` and don't use the layout.

**Next:** the optional side lessons [10 · String pool](10-string-pool-tutorial.md) and [11 · Sub-arenas](11-sub-arena-tutorial.md), or go straight to [12 · Lexer](12-lexer-tutorial.md).
