# 02 · Put the engine's memory index at byte zero

> [!info] What you'll accomplish
> 📍 **Place** the memory index at byte zero and locate `Game` by its fixed slot.
>
> 📏 **Check** that all three regions fit before placing them.

Open `memorymigration/memorymigration.slnx` from the repository root, select **Debug | x64**, and confirm that the [initialization tests](00b-google-test-tutorial.md) pass before changing the layout. Extend the existing C `memory.lib` and add cases in the same Google Test project.

**Where this fits in migration.** Step 00b initialized a header but had no regions to look up. Step 01a accepted region offsets provided by a test. Now give the engine a place to record where it actually put its regions. The engine uses these slots for normal access; Step 02a reads them inside the engine to describe placement for the host.

## 1. Give each region a fixed slot

The block starts with `Memory`. Each slot contains a byte offset **from the block base**, not a pointer. `REGION_GAME` is a slot number, not a byte offset.

![Example byte grid: the 64-byte Memory index starts at zero, the three markers start at 64, 68, and 72, and the first free byte is 76. No padding is needed in this example.](diagrams/memory-index.svg)

In `memorymigration/memory/memory.h`, replace the `Memory` definition with the following types, keeping them inside the existing header guard. Use the enum constants as direct indexes into `regions`; no lookup function is needed.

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

`Marker` stands in for each region's real payload so this fixture needs just one placement rule.

## 2. Place only `Game` first

Add the helper and test after the existing `CopyPlan` tests. Keep those tests; the `// ...` comment shows where the new code goes. Fatal assertions stop the helper before it reads an invalid offset, while the calling test still frees the block.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing tests, including CopyPlan.MatchesTwoRegionsByName)

// Add this helper above the new MemoryIndex test.
static void CheckGameSlot(MemoryBlock block)
{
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

TEST(MemoryIndex, FindsGameInFixedSlot)
{
    const size_t capacity = 256;
    MemoryBlock block = {
        .base = (unsigned char *)malloc(capacity),
        .capacity = capacity,
    };
    ASSERT_TRUE(block.base != NULL);
    CheckGameSlot(block);
    free(block.base);
}
```

> [!failure] Red
> Leave the header-only initializer in place and run `MemoryIndex.FindsGameInFixedSlot`. The `Game` entry is zero-initialized, so its offset is `0`, inside the header. The test stops at `ASSERT_GE(game->offset, sizeof(Memory))`, before reading any marker.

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

Rerun `FindsGameInFixedSlot`: expect one pass. The earlier header-only `front` expectation no longer applies. In the next checkpoint, update it for region placement and strengthen the minimum-capacity test.

## 3. Require the other regions before adding a loop

In `test.cpp`, replace the old `front` assertion in `CheckCursors` with these checks. Distinct markers aren't needed here: the sizes prove the slots are populated, and the offsets prove placement order. In `MemoryInit.RejectsUndersizedBlock`, pass `sizeof(storage)` as the capacity: a header alone no longer fits the layout.

```c file:memorymigration/memory_test/test.cpp
static void CheckCursors(MemoryBlock block)
{
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;

    // Replace the header-only front check with these region checks.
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

    EXPECT_EQ(block.capacity, index->back);  // Keep this check.
}

// ... (your existing MemoryInit.SetsCursors test)
```

Read each assertion as **the first byte after this region is exactly where the next one begins**. In this example, the header and any padding end at byte `64`. Each region holds one four-byte `Marker`. The grid starts at the first payload byte rather than showing the whole header.

![Offset arrows point to Engine at 64, Game at 68, and Editor at 72. Each size brace spans four bytes. The labeled sums show why Engine ends where Game starts, Game ends where Editor starts, and Editor ends at front, byte 76.](diagrams/region-boundaries.svg)

The hex numbers inside the grid are **byte offsets from the block’s base**, not stored values. For example, `0x40` is byte `64` in decimal. Each arrow shows **where its region starts** (`offset`), and each brace spans **the bytes that region occupies** (`size`). The sums label both inputs so you can trace each number back to the grid. Start at `engine->offset = 64` and count four occupied bytes: `64`, `65`, `66`, and `67`. Adding the size gives `68`, the **first byte not occupied by Engine**, not its last byte. That is exactly where `Game` should start. The same calculation gives `72` for `Editor` and `76` for `front`. If `Game` started at `69`, there would be a gap at byte `68`; if it started at `67`, it would overlap `Engine`. Neither is expected in this fixture because every region contains the same `Marker` type. Later, with real state types, a region may need alignment padding before it starts.

> [!failure] Red
> Run `MemoryInit.SetsCursors`. `Engine` has size zero.

> [!success] Green
> Keep the padding check. For one marker we asked whether `usable` held at least `stride` bytes. Now divide `usable` by `stride` to count **whole markers**: with `11` usable bytes and a stride of `4`, two markers fit and three bytes are left over. Comparing the count also avoids multiplying sizes before checking that they fit. In `memory_init`, replace only the `if (usable < stride)` check with the `markers_that_fit` calculation and guard below. Then replace the direct `Game` placement block, from its comment through `cursor += stride`, with the loop shown here.

```c file:memorymigration/memory/memory.c
bool memory_init(MemoryBlock block)
{
    // ... (keep the header and padding checks and the usable calculation)

    const size_t markers_that_fit = usable / stride;
    if (markers_that_fit < REGION_COUNT) {
        return false;
    }

    // ... (keep cursor += padding and the index/bytes declarations)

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

Now `Game` keeps its marker value but moves after `Engine`; the lookup test still passes because it follows the index, not a hard-coded byte offset.

Build and run `MemoryInit` and `MemoryIndex`: expect four passes. If the layout does not fit, none of its entries should be written. The fit check happens before writing anything. [`malloc` supplies a suitably aligned base](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.20.3) for this fixture; a multiple of `sizeof(Marker)` keeps the markers on valid array-style strides without C11 `_Alignof`. For heterogeneous regions, align each region separately. The slot is a compile-time constant. The test checks the byte range recorded in that slot before it reads the marker.

## Review: the index is not migration metadata

The index says **where a region begins**. A separate generated field table says **where a field begins within that region**. If `Game` starts at byte 128 and its `hp` is at byte 4, the field is at byte 132 after validating both ranges. See [Step 05](05-c-codegen-tutorial.md#5.%20Emit%20the%20tables%20and%20shared%20API) for the field table.

Byte zero is a location contract, not a layout contract. Each DLL describes its own block. The host matches regions by stable names, not by enum ordinal, and copies payload fields only. Copying the source index would overwrite the offsets computed by the destination DLL.

**Predict, then verify.** In `MemoryInit.SetsCursors`, temporarily set the fixture's capacity to `76`, the exact end shown in the Debug x64 grid. Predict the relationship between `front` and `back` before running the case: both should be `76`, so nothing is free. Restore the original capacity. Use `FindsGameInFixedSlot` to verify that a caller follows the index rather than a hard-coded address.

## Optional follow-up: strings and sub-arenas

Both lessons reuse the same C library and Google Test project. You can work through either one after this step.

- [02b · Store and migrate strings by offset](02b-string-pool-tutorial.md): grow a string pool down from `back`, test the terminator boundary, and install a new reference after copying into another block.
- [02c · Reserve and use independent sub-arenas](02c-sub-arena-tutorial.md): reserve aligned ranges from `front`, allocate with local cursors, and prove why scratch references must not outlive a reset.

Next: [02a · Describe a live block without exposing its index](02a-live-layout-tutorial.md). Revisit sub-arenas before [07 · Array migration](07-array-migration-tutorial.md).
