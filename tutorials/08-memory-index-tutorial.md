# 08 · Put the engine's memory index at byte zero

> [!info] What you'll accomplish
> 📍 **Place** the memory index at byte zero and locate `Game` by its fixed slot.
>
> 📏 **Check** that all three regions fit before placing them.

**Prerequisites.** Finish Lessons [00](00-bootstrap-tutorial.md) through [07](07-copy-plan-tutorial.md). The [initialization tests](05-memory-init-tutorial.md) must pass before you change the layout: run `build.exe` (POSIX: `./build`), then `out\memory_test.exe --filter=MemoryInit.*` (POSIX: `out/memory_test '--filter=MemoryInit.*'`, quoted so zsh doesn't expand the `*`). Expect `[  PASSED  ] 3 tests.` Every test in this lesson goes in `memorymigration/memory_test/memory_test.c`, and every library change in `memorymigration/memory/memory.h` and `memory.c`, all of which Lesson 05 already put in the builder's lists. No new files, so no list edits.

**Where this fits in migration.** Lesson 05 initialized a header but had no regions to look up. Lesson 07 accepted region offsets provided by a test. Now give the engine a place to record where it actually put its regions. The engine uses these slots for normal access; Lesson 09 reads them inside the engine to describe placement for the host.

> [!tip] Porting from the Google Test version
> If you finished this lesson under Google Test, your `memory_init` already places all three markers, and Lesson 05's port already moved the `MemoryInit` tests into `memory_test.c`. What's left in `test.cpp` is `CheckGameSlot` and `MemoryIndex.FindsGameInFixedSlot`.
>
> 1. **Cut** both from `test.cpp` and paste them into `memory_test.c` after the `CopyPlan` tests. `TEST` becomes `UTEST`; the assertions keep their names.
> 2. **Inline `CheckGameSlot`** into the test, exactly like Lesson 05 inlined `CheckCursors`: a utest assertion writes to its own test's `utest_result` parameter, so it doesn't compile inside a helper function. Replace `malloc`/`free` with the test arena. §2 shows the finished test.
> 3. **Add `MemoryInit.RejectsBlockMissingOneRegion`** from §3. Your `test.cpp` never had it, though your `memory_init` has the `markers_that_fit` guard it drives. It passes on its first run, so do §3's mutation check.
> 4. **Update `MemoryInit.RejectsUndersizedBlock`** as §3 says: advertise `sizeof(Memory)`, not one byte less.
> 5. **Delete the leftover `if (usable < stride)` check** in `memory_init`. §3 replaces it with the `markers_that_fit` guard; yours has both.
>
> Then run `out\memory_test.exe --filter=Memory*` (POSIX: `out/memory_test '--filter=Memory*'`). The filter matches both `MemoryInit` and `MemoryIndex`. Expect `[  PASSED  ] 5 tests.`

## 1. Give each region a fixed slot

The block starts with `Memory`. Each slot contains a byte offset **from the block base**, not a pointer. `REGION_GAME` is a slot number, not a byte offset.

![Example byte grid: the 64-byte Memory index starts at zero, the three markers start at 64, 68, and 72, and the first free byte is 76. No padding is needed in this example.](diagrams/memory-index.svg)

In `memorymigration/memory/memory.h`, replace the `Memory` definition with the following types, keeping them inside the header guard. Use the enum constants as direct indexes into `regions`; no lookup function is needed.

```c file:memorymigration/memory/memory.h
// ... (keep MemoryBlock and the header includes above these types)

typedef enum {
    REGION_ENGINE,
    REGION_GAME,
    REGION_EDITOR,
    REGION_COUNT
} RegionType;

typedef struct {
    size_t offset;
    size_t size;
} Region;

typedef struct {
    size_t front;
    size_t back;
    Region regions[REGION_COUNT];
} Memory;

typedef struct { int value; } Marker;

// ... (keep memory_init and the other function declarations)
```

`Marker` stands in for each region's real payload so this fixture needs just one placement rule. On a 64-bit target (x64 or ARM64), `sizeof(Memory)` is `8 + 8 + 3 × 16 = 64` bytes; every number below assumes that.

## 2. Place only `Game` first

Append the test after the existing `CopyPlan` tests in `memory_test.c`. Keep those tests; the `// ...` comment shows where the new code goes. The test takes 256 bytes from the shared test arena (Lesson 03 §5). Each fatal `ASSERT_*` returns from the test before it reads an invalid offset, and there's nothing to free: the next test's `test_arena_reset` reclaims the bytes.

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing tests, including the CopyPlan tests)

UTEST(MemoryIndex, FindsGameInFixedSlot)
{
    Arena *arena = test_arena_reset();
    const size_t capacity = 256;
    MemoryBlock block = {
        .base = arena_alloc(arena, capacity, 16),
        .capacity = capacity,
    };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));

    const Memory *index = (const Memory *)block.base;
    const Region *game = &index->regions[REGION_GAME];
    ASSERT_GE(game->offset, sizeof(Memory));
    ASSERT_LE(game->offset, block.capacity);
    const size_t marker_stride = sizeof(Marker);
    const size_t bytes_past_boundary = game->offset % marker_stride;
    ASSERT_EQ(0u, bytes_past_boundary);
    ASSERT_EQ(marker_stride, game->size);
    const size_t bytes_remaining = block.capacity - game->offset;
    ASSERT_LE(game->size, bytes_remaining);

    /* Add the offset to a byte pointer, not to the Memory pointer. */
    const unsigned char *bytes = block.base;
    const Marker *marker = (const Marker *)(bytes + game->offset);
    EXPECT_EQ(20, marker->value);
}
```

> [!failure] Red
> Leave Lesson 05's header-only initializer in place and run `build.exe`. The `Game` entry is zero-initialized, so its offset is `0`, inside the header. The test stops at `ASSERT_GE(game->offset, sizeof(Memory))`, before reading any marker. Under clang:
>
> ```text
> [ RUN      ] MemoryIndex.FindsGameInFixedSlot
> memorymigration/memory_test/memory_test.c:…: Failure
>   Expected : (game->offset) >= (sizeof(Memory))
>     Actual : 0 vs 64
> [  FAILED  ] MemoryIndex.FindsGameInFixedSlot (…ns)
> ```
>
> MSVC prints only the file, the line, and `Failure` without the values ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)).

> [!success] Green
> Place one `Marker` in the known `Game` slot. `cursor` is the next free byte after the header. `stride` is `sizeof(Marker)`, the distance between consecutive markers. The block starts at an address aligned for `Marker`, so offsets that are multiples of the stride work for this fixture.

Work through the math before changing the code. Suppose, just for this example, that the next free byte is `10` and the stride is `4`. Marker boundaries are `0, 4, 8, 12, 16, …`. The remainder `10 % 4` is `2`: you're two bytes past the previous boundary at `8`. You need to skip `4 - 2 = 2` more bytes to reach `12`. If the cursor is already at `12`, the remainder is zero and you skip nothing.

![Padding uses bytes 10 and 11. The marker uses bytes 12 through 15. Byte 16 is next free.](diagrams/marker-padding.svg)

Now check the space in two steps. With capacity `15`, there are `15 - 10 = 5` bytes left. Padding takes `2`, leaving `3` for a four-byte marker, so reject the block. Capacity `16` leaves exactly `4` after padding, so the marker fits. Check that the padding fits **before** subtracting it: `size_t` is unsigned, so subtracting too much would wrap instead of producing a negative number. These checks happen before any write.

```c file:memorymigration/memory/memory.c
// ... (keep the includes; replace memory_init below)

bool memory_init(MemoryBlock block)
{
    if (!block.base || block.capacity < sizeof(Memory)) {
        return false;
    }

    size_t cursor = sizeof(Memory);
    const size_t stride = sizeof(Marker);
    const size_t remainder = cursor % stride;
    size_t padding = 0;
    if (remainder != 0) {
        padding = stride - remainder;
    }

    /* The header check above guarantees cursor <= block.capacity. */
    const size_t remaining = block.capacity - cursor;
    if (padding > remaining) {
        return false;
    }

    const size_t usable = remaining - padding;
    if (usable < stride) {
        return false;
    }
    cursor += padding;

    Memory *index = (Memory *)block.base;
    unsigned char *bytes = block.base;
    /* Start with just Game; leave the other slots empty. */
    *index = (Memory){0};
    index->regions[REGION_GAME] = (Region){.offset = cursor, .size = stride};
    *(Marker *)(bytes + cursor) = (Marker){.value = 20};
    cursor += stride;
    index->front = cursor;
    index->back = block.capacity;
    return true;
}

// ... (keep copy_field and the planner helpers)
```

Run `build.exe`: `FindsGameInFixedSlot` passes.

> [!warning] Expected failure: `MemoryInit.SetsCursors`
> The same run shows one other red. `SetsCursors` still has Lesson 05's header-only check, `EXPECT_EQ(sizeof(Memory), index->front)`, so it now fails with `front` = `68` where it expects `64` (clang: `Actual : 64 vs 68`): the `Game` marker occupies bytes 64–67, so the first free byte moved to 68. That failure is expected. §3 replaces the check with region-placement checks and strengthens the minimum-capacity test.

## 3. Require the other regions before adding a loop

In `memory_test.c`, replace the whole `MemoryInit.SetsCursors` test with the version below. Only the block of region checks is new; the allocation and the `back` check are Lesson 05's. Distinct markers aren't needed here: the sizes prove the slots are populated, and the offsets prove placement order.

```c file:memorymigration/memory_test/memory_test.c
UTEST(MemoryInit, SetsCursors)
{
    Arena *arena = test_arena_reset();
    const size_t capacity = 256;
    /* 16 is at least the alignment of every member of Memory. */
    MemoryBlock block = {
        .base = arena_alloc(arena, capacity, 16),
        .capacity = capacity,
    };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;

    /* Replaces the header-only front check. */
    const Region *engine = &index->regions[REGION_ENGINE];
    const Region *game = &index->regions[REGION_GAME];
    const Region *editor = &index->regions[REGION_EDITOR];
    ASSERT_EQ(sizeof(Marker), engine->size);
    ASSERT_EQ(sizeof(Marker), editor->size);
    const size_t after_engine = engine->offset + engine->size;
    const size_t after_game = game->offset + game->size;
    const size_t after_editor = editor->offset + editor->size;
    EXPECT_EQ(after_engine, game->offset);
    EXPECT_EQ(after_game, editor->offset);
    EXPECT_EQ(after_editor, index->front);

    EXPECT_EQ(block.capacity, index->back);  /* Keep this check. */
}
```

In `MemoryInit.RejectsUndersizedBlock`, advertise the header alone: a header no longer fits the layout. Allocate room for the header and all three markers so a wrong `true` still writes only bytes the test owns, and keep Lesson 05's poison check:

```c file:memorymigration/memory_test/memory_test.c
UTEST(MemoryInit, RejectsUndersizedBlock)
{
    Arena *arena = test_arena_reset();
    /* Real storage for the header and all three markers; advertise the header alone. */
    MemoryBlock block = {
        .base = arena_alloc(arena, sizeof(Memory) + REGION_COUNT * sizeof(Marker), 16),
        .capacity = sizeof(Memory),
    };
    ASSERT_TRUE(block.base != NULL);

    EXPECT_FALSE(memory_init(block));
    /* Still poison: a rejected block gets no header. */
    EXPECT_EQ(0xCD, block.base[0]);
}
```

This one already passes: §2's `usable < stride` check rejects zero usable bytes.

Read each `SetsCursors` assertion as **the first byte after this region is exactly where the next one begins**. In this example, the header and any padding end at byte `64`. Each region holds one four-byte `Marker`. The grid starts at the first payload byte rather than showing the whole header.

![Offset arrows point to Engine at 64, Game at 68, and Editor at 72. Each size brace spans four bytes. The labeled sums show why Engine ends where Game starts, Game ends where Editor starts, and Editor ends at front, byte 76.](diagrams/region-boundaries.svg)

The hex numbers inside the grid are **byte offsets from the block’s base**, not stored values. For example, `0x40` is byte `64` in decimal. Each arrow shows **where its region starts** (`offset`), and each brace spans **the bytes that region occupies** (`size`). The sums label both inputs so you can trace each number back to the grid. Start at `engine->offset = 64` and count four occupied bytes: `64`, `65`, `66`, and `67`. Adding the size gives `68`, the **first byte not occupied by Engine**, not its last byte. That is exactly where `Game` should start. The same calculation gives `72` for `Editor` and `76` for `front`. If `Game` started at `69`, there would be a gap at byte `68`; if it started at `67`, it would overlap `Engine`. Neither is expected in this fixture because every region contains the same `Marker` type. Later, with real state types, a region may need alignment padding before it starts.

> [!failure] Red
> Run `build.exe`. `MemoryInit.SetsCursors` stops at the first region check because `Engine` has size zero (clang: `Expected : (sizeof(Marker)) == (engine->size)`, `Actual : 4 vs 0`).

> [!success] Green
> Replace the direct `Game` placement block in `memory_init`, from its comment through `cursor += stride`, with the loop shown here. Leave the `if (usable < stride)` check alone for now; the next test shows why it is no longer enough.

```c file:memorymigration/memory/memory.c
bool memory_init(MemoryBlock block)
{
    // ... (keep the header and padding checks, the usable check, cursor += padding,
    //      and the index/bytes declarations)

    *index = (Memory){0};
    for (size_t i = 0; i < REGION_COUNT; ++i) {
        index->regions[i] = (Region){.offset = cursor, .size = stride};
        /* Slots 0, 1, 2 get marker numbers 1, 2, 3, then values 10, 20, 30. */
        const int marker_number = (int)i + 1;
        *(Marker *)(bytes + cursor) = (Marker){.value = 10 * marker_number};
        cursor += stride;
    }

    // ... (keep the front and back assignments and success return)
}
```

Now `Game` keeps its marker value but moves after `Engine`; the lookup test still passes because it follows the index, not a hard-coded byte offset. Run `build.exe`, then `out\memory_test.exe --filter=Memory*` (POSIX: `out/memory_test '--filter=Memory*'`). The pattern matches both `MemoryInit` and `MemoryIndex`: expect `[  PASSED  ] 4 tests.`

The loop writes three markers, but the only size check still asks whether **one** marker fits. Append this case after `MemoryInit.RejectsUndersizedBlock`. Its block has room after the header for two markers, not three. A plain struct needs no arena, so it stays on the stack:

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing MemoryInit.RejectsUndersizedBlock test)

UTEST(MemoryInit, RejectsBlockMissingOneRegion)
{
    /* Real room for the header and all three markers... */
    struct {
        Memory index;
        Marker markers[REGION_COUNT];
    } storage = {0};
    /* ...but advertise one marker less: 64 + 2 * 4 = 72 bytes on a 64-bit target. */
    MemoryBlock block = {
        .base = (unsigned char *)&storage,
        .capacity = sizeof(Memory) + 2 * sizeof(Marker),
    };
    EXPECT_FALSE(memory_init(block));
}
```

Only the advertised capacity is short; `storage` really holds the third marker, so the red run's write to bytes 72–75 stays inside real memory and fails as an assertion instead of corrupting the stack.

> [!failure] Red
> `RejectsBlockMissingOneRegion` reports `true` (clang: `Expected : false`, `Actual : true`). `72 - 64 = 8` usable bytes pass `usable < stride`, and the loop writes all three markers, the last one past the advertised capacity.

> [!success] Green
> Keep the padding check. For one marker we asked whether `usable` held at least `stride` bytes. Now divide `usable` by `stride` to count **whole markers**: with `11` usable bytes and a stride of `4`, two markers fit and three bytes are left over. Here `8 / 4` is `2`, one short of `REGION_COUNT`. Comparing the count also avoids multiplying sizes before checking that they fit. In `memory_init`, replace the `if (usable < stride)` check with the `markers_that_fit` calculation and guard below.

```c file:memorymigration/memory/memory.c
bool memory_init(MemoryBlock block)
{
    // ... (keep the header and padding checks and the usable calculation)

    const size_t markers_that_fit = usable / stride;
    if (markers_that_fit < REGION_COUNT) {
        return false;
    }

    // ... (keep cursor += padding, the index/bytes declarations, and the loop)
}
```

Run `build.exe`, then the `Memory*` filter again: expect `[  PASSED  ] 5 tests.` Mutation check: change `REGION_COUNT` in the guard to `1`. Only `RejectsBlockMissingOneRegion` fails, which is why it exists: `RejectsUndersizedBlock` leaves zero usable bytes and can't tell "one marker fits" from "all three fit". Restore the guard.

If the layout does not fit, none of its entries should be written. The fit check happens before writing anything. The test takes its block from `arena_alloc` with alignment `16`, a multiple of `Marker`'s alignment, so the base suits this fixture; a multiple of `sizeof(Marker)` keeps the markers on valid array-style strides without C11 `_Alignof` (the size of an array element is a multiple of its alignment, [C99 §6.5.3.4 and §6.2.5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). For heterogeneous regions, align each region separately. The slot is a compile-time constant. The test checks the byte range recorded in that slot before it reads the marker.

**Common failure.** `MemoryIndex.FindsGameInFixedSlot` runs no tests under the filter: `out\memory_test.exe --list-tests` doesn't show it. Check that you put it in `memory_test.c`, not in the old `test.cpp`, which the builder doesn't compile.

## Review: the index is not migration metadata

The index says **where a region begins**. A separate generated field table says **where a field begins within that region**. If `Game` starts at byte 128 and its `hp` is at byte 4, the field is at byte 132 after validating both ranges. See [Lesson 13](13-c-codegen-tutorial.md#5.%20Emit%20the%20tables%20and%20shared%20API) for the field table.

Byte zero is a location contract, not a layout contract. Each DLL describes its own block. The host matches regions by stable names, not by enum ordinal, and copies payload fields only. Copying the source index would overwrite the offsets computed by the destination DLL.

**Predict, then verify.** In `MemoryInit.SetsCursors`, temporarily set `capacity` to `76`, the exact end shown in the 64-bit grid. Predict the relationship between `front` and `back` before running the case: both should be `76`, so nothing is free. Restore the original capacity. Use `FindsGameInFixedSlot` to verify that a caller follows the index rather than a hard-coded address.

## Optional follow-up: strings and sub-arenas

Both lessons add to the same `memory.c` and `memory_test.c`. You can work through either one after Lesson 09.

- [10 · Store and migrate strings by offset](10-string-pool-tutorial.md): grow a string pool down from `back`, test the terminator boundary, and install a new reference after copying into another block.
- [11 · Reserve and use independent sub-arenas](11-sub-arena-tutorial.md): reserve aligned ranges from `front`, allocate with local cursors, and prove why scratch references must not outlive a reset.

## What you proved

- The engine records each region's placement at byte zero and finds `Game` by slot, not by a hard-coded address.
- `memory_init` refuses a block that can't hold all three regions, before writing anything.

What you haven't proved: the host still can't see where `Game` lives without reading the engine's private index. **Next:** [09 · Describe a live block without exposing its index](09-live-layout-tutorial.md). Revisit sub-arenas before [15 · Array migration](15-array-migration-tutorial.md).
