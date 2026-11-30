# 02c · Reserve and use independent sub-arenas

> [!info] What you'll accomplish
> 📏 **Reserve** two aligned ranges by advancing root `front`.
>
> 🧪 **Prove** that local cursors are independent and scratch bytes can be reused.

Finish [Step 02](02-memory-index-tutorial.md).

**Where this fits in migration.** The root index lays out the block but does not decide which bytes can be reused after a phase ends. Persistent state may need to survive a reload; scratch bytes do not. Reserve independent ranges so resetting scratch can't release live state. This optional lesson models the state ranges that an arena-backed array can occupy in [Step 07](07-array-migration-tutorial.md), not the host's separate arena for layout snapshots.

This exercise is independent of [the string pool](02b-string-pool-tutorial.md), but the two can coexist: reservations grow root `front` and must stop at `back`.

Work from the repository root in `memorymigration/memorymigration.slnx`, **Debug | x64**. Declarations go inside the existing C linkage guards in `memorymigration/memory/memory.h`, implementations go into the `memory` static library's `memory.c`, and the C++20 tests go into `memorymigration/memory_test/test.cpp`. Build both projects and run each named case in Test Explorer. None of these helpers is required by the DLL ABI.

## 1. Reserve aligned ranges from `front`

A `SubArena` is a descriptor, not an owner. Its `start` is block-relative, `capacity` is the size of the reserved range in bytes, and `cursor` counts bytes used **within** that range. The root index records the root cursor; this exercise keeps the two descriptors in test variables. In the engine, keep one authoritative descriptor per range with the engine state, not copies with independent cursors for the same range.

Add the following after `memory_init` and before the copy/planner API (leave any string helpers in place):

```c file:memorymigration/memory/memory.h
bool memory_init(MemoryBlock block);

typedef struct {
    size_t start;
    size_t capacity;
    size_t cursor;
} SubArena;

bool memory_reserve_sub_arena(MemoryBlock block, size_t capacity,
                              SubArena *result);
/* ... keep the existing declarations ... */
```

Between `memory_init` and `copy_field` in `memory.c`, add this compiling stub:

```c file:memorymigration/memory/memory.c
/* ... existing memory_init and any string helpers ... */
bool memory_reserve_sub_arena(MemoryBlock block, size_t capacity,
                              SubArena *result)
{
    (void)block;
    (void)capacity;
    (void)result;
    return false;
}
/* ... existing copy_field ... */
```

Append the fixture below to `test.cpp`. Include `<cstdlib>` near the existing includes if necessary. The case uses this lesson's Windows x64 fixture: `sizeof(Memory) == 64`, three four-byte markers, and initial `front == 76`. The two requested capacities are five bytes and eight bytes. The helper owns no memory, so the outer test still frees the block if a fatal assertion returns from the helper.

```c file:memorymigration/memory_test/test.cpp
// ... existing tests ...
static void CheckSubArenaReservation(MemoryBlock block)
{
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;
    ASSERT_EQ(76u, index->front); // Step 02 x64 fixture.
    SubArena persistent = {};
    SubArena scratch = {};
    ASSERT_TRUE(memory_reserve_sub_arena(block, 5, &persistent));
    ASSERT_TRUE(memory_reserve_sub_arena(block, 8, &scratch));
    EXPECT_EQ(76u, persistent.start);
    EXPECT_EQ(5u, persistent.capacity);
    EXPECT_EQ(0u, persistent.cursor);
    EXPECT_EQ(84u, scratch.start);
    EXPECT_EQ(8u, scratch.capacity);
    EXPECT_EQ(0u, scratch.cursor);
    EXPECT_EQ(92u, index->front);
    EXPECT_EQ(256u, index->back);
}

TEST(SubArenas, ReservesSeparateAlignedRanges)
{
    MemoryBlock block = {.base = (unsigned char *)malloc(256), .capacity = 256};
    ASSERT_NE(nullptr, block.base);
    CheckSubArenaReservation(block);
    free(block.base);
}
```

> [!failure] Red
> `ReservesSeparateAlignedRanges` fails at the first reservation. If it fails earlier at `front`, complete Step 02 first.

> [!success] Green
> Replace the stub body below. Use a fixed four-byte **offset boundary** for this byte-only lesson. The storage in the tests comes from `malloc`; the range start alone doesn't establish alignment for arbitrary types, and local byte allocations aren't individually rounded. See [Step 03](03-arena-tutorial.md) before adding typed allocations.

```c file:memorymigration/memory/memory.c
/* ... inside memory_reserve_sub_arena ... */
    if (!block.base || block.capacity < sizeof(Memory) || !result || capacity == 0) {
        return false;
    }
    Memory *index = (Memory *)block.base;
    if (index->back > block.capacity) {
        return false;
    }
    if (index->front < sizeof(Memory) || index->front > index->back) {
        return false;
    }

    const size_t alignment = 4; /* Round the block-relative start to a multiple of four. */
    const size_t remainder = index->front % alignment;
    size_t padding = 0;
    if (remainder != 0) {
        padding = alignment - remainder;
    }
    const size_t gap = index->back - index->front;
    if (padding > gap) {
        return false;
    }
    const size_t usable = gap - padding;
    if (capacity > usable) {
        return false;
    }

    const size_t start = index->front + padding;
    const size_t end = start + capacity;
    *result = (SubArena){.start = start, .capacity = capacity, .cursor = 0};
    index->front = end;
    return true;
```

The persistent range begins at `76 = 0x4C`, takes five bytes (`76–80`), and leaves `front = 81`. `81 % 4 = 1` byte past the previous boundary, so `4 − 1 = 3` padding bytes are needed. Scratch starts at `84 = 0x54`, uses eight bytes (`84–91`), and leaves `front = 92`. The padding is **not** part of either range. If the test reports scratch starting at `81`, check that you added padding to `start`, not to the requested capacity.

![One cell per byte: persistent spans five bytes from 0x4C, three padding bytes bring scratch to 0x54, and eight scratch bytes bring root front to 0x5C.](diagrams/sub-arena-ranges.svg)

Use the padding cells to predict the next test: if `back` stops at `0x5C`, is there room to reserve nine scratch bytes? The gap starts before the padding; only the eight bytes at `0x54`–`0x5B` are usable.

### Check that alignment padding counts against the gap

Append this regression case. Here `back = 92` stands in for the start of an occupied string pool; the test changes the cursor directly only to create a small remaining gap. With `front = 81`, subtract `3` padding bytes from the `11`-byte gap: exactly `8` bytes are usable, not `9`.

```c file:memorymigration/memory_test/test.cpp
// ... existing SubArenas.ReservesSeparateAlignedRanges ...
static void CheckSubArenaCollision(MemoryBlock block)
{
    ASSERT_TRUE(memory_init(block));
    Memory *index = (Memory *)block.base;
    SubArena persistent = {};
    ASSERT_TRUE(memory_reserve_sub_arena(block, 5, &persistent));
    ASSERT_EQ(81u, index->front);
    index->back = 92;
    SubArena scratch = {};
    EXPECT_FALSE(memory_reserve_sub_arena(block, 9, &scratch));
    EXPECT_EQ(81u, index->front);
    EXPECT_EQ(92u, index->back);
    EXPECT_EQ(0u, scratch.capacity);
    ASSERT_TRUE(memory_reserve_sub_arena(block, 8, &scratch));
    EXPECT_EQ(84u, scratch.start);
    EXPECT_EQ(index->back, index->front);
}

TEST(SubArenas, CountsPaddingBeforeCheckingFit)
{
    MemoryBlock block = {.base = (unsigned char *)malloc(256), .capacity = 256};
    ASSERT_NE(nullptr, block.base);
    CheckSubArenaCollision(block);
    free(block.base);
}
```

The case should pass with the implementation above. If the nine-byte request succeeds, check that you compare against `usable`, not `gap`.

## 2. Bump the local cursor, not the root cursor

Add `bool sub_arena_take(SubArena *arena, size_t bytes, size_t *offset);` directly after `memory_reserve_sub_arena` in `memory.h`. Add a compiling stub in `memory.c` immediately after the reservation helper: cast each of `arena`, `bytes`, and `offset` to `void` and return `false`. This function receives an authentic, previously reserved descriptor, not untrusted metadata; it deliberately doesn't receive or change the root index.

Append these cases. Each successful call returns a **block-relative** offset; only the descriptor's `cursor` is local. The marker fixture makes the distinction visible: the first scratch allocation has offset `84` but leaves cursor `3`.

```c file:memorymigration/memory_test/test.cpp
// ... existing SubArenas cases ...
static void CheckIndependentCursors(MemoryBlock block)
{
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;
    SubArena persistent = {};
    SubArena scratch = {};
    ASSERT_TRUE(memory_reserve_sub_arena(block, 5, &persistent));
    ASSERT_TRUE(memory_reserve_sub_arena(block, 8, &scratch));
    const size_t root_front = index->front;
    size_t persistent_offset = 0;
    size_t scratch_offset = 0;

    ASSERT_TRUE(sub_arena_take(&persistent, 2, &persistent_offset));
    EXPECT_EQ(persistent.start, persistent_offset);
    EXPECT_EQ(0u, scratch.cursor);
    EXPECT_EQ(root_front, index->front);

    ASSERT_TRUE(sub_arena_take(&scratch, 3, &scratch_offset));
    EXPECT_EQ(scratch.start, scratch_offset);
    EXPECT_EQ(3u, scratch.cursor);
    EXPECT_EQ(2u, persistent.cursor);
    EXPECT_EQ(root_front, index->front);

    ASSERT_TRUE(sub_arena_take(&scratch, 5, &scratch_offset));
    EXPECT_EQ(87u, scratch_offset);
    EXPECT_EQ(8u, scratch.cursor);
    EXPECT_FALSE(sub_arena_take(&scratch, 1, &scratch_offset));
    EXPECT_EQ(87u, scratch_offset);
    EXPECT_EQ(8u, scratch.cursor);
    EXPECT_EQ(root_front, index->front);
}

TEST(SubArenas, AllocatesWithoutMovingOtherCursors)
{
    MemoryBlock block = {.base = (unsigned char *)malloc(256), .capacity = 256};
    ASSERT_NE(nullptr, block.base);
    CheckIndependentCursors(block);
    free(block.base);
}
```

> [!failure] Red
> `AllocatesWithoutMovingOtherCursors` fails at the first `sub_arena_take`.

> [!success] Green
> Replace the stub body:

```c file:memorymigration/memory/memory.c
/* ... inside sub_arena_take ... */
    if (!arena || !offset || bytes == 0) {
        return false;
    }
    if (arena->cursor > arena->capacity) {
        return false;
    }
    const size_t local_remaining = arena->capacity - arena->cursor;
    if (bytes > local_remaining) {
        return false;
    }

    /* Reservation already proved that start + capacity fits in the block. */
    const size_t allocation_offset = arena->start + arena->cursor;
    arena->cursor += bytes;
    *offset = allocation_offset;
    return true;
```

After using three of eight scratch bytes, `8 − 3 = 5` bytes remain. The next five fit exactly and begin at `84` (start) `+ 3` (prior cursor) `= 87` (allocation offset). A further one-byte request fails without changing the cursor or output. If the second offset is `3`, you returned the local cursor instead of the block-relative offset.

## 3. Observe why a persistent reference must not point into scratch

Append this final case. It keeps the persistent offset from `persistent` while the scratch offset stays inside the temporary phase. This is a lifetime convention, not a property that `size_t` can enforce. The saved scratch offset in the test is used only to compare addresses numerically and prove reuse, never to read expired data.

```c file:memorymigration/memory_test/test.cpp
// ... existing SubArenas cases ...
static void CheckScratchReuse(MemoryBlock block)
{
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;
    SubArena persistent = {};
    SubArena scratch = {};
    ASSERT_TRUE(memory_reserve_sub_arena(block, 5, &persistent));
    ASSERT_TRUE(memory_reserve_sub_arena(block, 8, &scratch));
    const size_t root_front = index->front;
    size_t saved_offset = 0;
    ASSERT_TRUE(sub_arena_take(&persistent, 1, &saved_offset));
    ASSERT_LT(saved_offset, block.capacity);
    block.base[saved_offset] = 42;

    size_t first_scratch = 0;
    ASSERT_TRUE(sub_arena_take(&scratch, 1, &first_scratch));
    ASSERT_LT(first_scratch, block.capacity);
    block.base[first_scratch] = 7;
    scratch.cursor = 0; // End the phase: all preceding scratch allocations expire.

    size_t reused_scratch = 0;
    ASSERT_TRUE(sub_arena_take(&scratch, 1, &reused_scratch));
    ASSERT_LT(reused_scratch, block.capacity);
    EXPECT_EQ(first_scratch, reused_scratch);
    block.base[reused_scratch] = 99;
    EXPECT_EQ(42, block.base[saved_offset]);
    EXPECT_EQ(1u, persistent.cursor);
    EXPECT_EQ(root_front, index->front);
}

TEST(SubArenas, ScratchReuseDoesNotOverwritePersistentBytes)
{
    MemoryBlock block = {.base = (unsigned char *)malloc(256), .capacity = 256};
    ASSERT_NE(nullptr, block.base);
    CheckScratchReuse(block);
    free(block.base);
}
```

All four `SubArenas` tests should pass. Resetting scratch doesn't free any root bytes or clear the scratch range; it makes those bytes available for a new use. A saved scratch offset can still be in bounds and yet refer to a different object. Only publish offsets from the persistent range to long-lived state. This lesson proves the allocation boundaries and the reason for the lifetime rule; enforcing it with distinct reference types is a separate design step.

**Predict, then verify.** In `SubArenas.ScratchReuseDoesNotOverwritePersistentBytes`, temporarily skip `scratch.cursor = 0`. Predict which assertion changes: the second scratch offset is now one byte later, but the persistent marker is still `42` and root `front` still doesn't move. Rerun, then restore the reset and check that all four cases pass. Continue to [Step 03](03-arena-tutorial.md) for alignment of individual allocations.
