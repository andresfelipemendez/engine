# 11 · Reserve and use independent sub-arenas

> [!info] What you'll accomplish
> 📏 **Reserve** two aligned ranges by advancing root `front`.
>
> 🧪 **Prove** that local cursors are independent and scratch bytes can be reused.

**Prerequisites.** Finish [Lesson 08](08-memory-index-tutorial.md): `out\memory_test.exe --filter=Memory*` (POSIX: `out/memory_test '--filter=Memory*'`) passes 5 tests. Work from the repository root. Declarations go in `memorymigration/memory/memory.h` before `#endif`, code in `memory.c`, tests in `memorymigration/memory_test/memory_test.c`; the builder already compiles all three. Run `build.exe` (POSIX: `./build`) after each step. None of these helpers is required by the DLL ABI.

**Where this fits in migration.** The root index lays out the block but does not decide which bytes can be reused after a phase ends. Persistent state may need to survive a reload; scratch bytes do not. Reserve independent ranges so resetting scratch can't release live state. This optional lesson models the state ranges that an arena-backed array can occupy in [Lesson 15](15-array-migration-tutorial.md), not the host's separate arena for layout snapshots.

**How this differs from Lesson 03's `arena_split`.** [Lesson 03 §2](03-lifetimes-tutorial.md#2.%20Split%20one%20arena%20into%20two) split one `Arena` into a lifetime arena and a frame arena, and §3.3 there showed a pointer outliving its frame. This lesson repeats that idea in a different place, and for a different reason. `arena_split` carves a child out of an `Arena`, and the child holds a **pointer** (`base`). A `SubArena` is carved out of the engine's `Memory` block by advancing the index's `front`, and it holds a **block-relative offset** (`start`). The engine block is the memory the host migrates into a new block on reload, and pointers into the old block mean nothing there, while offsets survive the copy. Same lifetime rule, offset form.

This exercise is independent of [the string pool](10-string-pool-tutorial.md), but the two can coexist: reservations grow root `front` and must stop at `back`.

Every test that needs a block takes it from the shared test arena (Lesson 03 §5): `Arena *arena = test_arena_reset();` first, then `arena_alloc`. That outer `Arena` only supplies the test's bytes. The `SubArena`s you build here live inside those bytes.

> [!tip] Porting from the Google Test version
> Your `test.cpp` has no `SubArenas` tests, so there's nothing to port: start at §1. If you did this lesson elsewhere under Google Test, the port is mechanical. `TEST` becomes `UTEST`; `{}` becomes `{0}`; `ASSERT_NE(nullptr, x)` becomes `ASSERT_TRUE(x != NULL)`. Every `malloc`/`free` pair becomes `test_arena_reset` plus `arena_alloc`. The `Check…` helpers can't keep their assertions, because a utest assertion only compiles inside a `UTEST` body: inline the single-use ones, and turn `CheckRejectedReservation` into the assertion-free `reserve_in_index` from §1.2. Then run `out\memory_test.exe --filter=SubArenas.*` and expect `[  PASSED  ] 13 tests.`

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

Append the test below to `memory_test.c`. It uses Lesson 08's fixture on a 64-bit target: `sizeof(Memory) == 64`, three four-byte markers, and initial `front == 76`. The two requested capacities are five bytes and eight bytes.

```c file:memorymigration/memory_test/memory_test.c
// ... existing tests ...

UTEST(SubArenas, ReservesSeparateAlignedRanges)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;
    ASSERT_EQ(76u, index->front); /* Lesson 08's fixture on a 64-bit target. */
    SubArena persistent = {0};
    SubArena scratch = {0};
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
```

> [!failure] Red
> Run `build.exe`. `SubArenas.ReservesSeparateAlignedRanges` fails at the first reservation (clang: `Expected : true`, `Actual : false`; MSVC prints only the file and line, see [Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)). If it fails earlier at `front`, complete Lesson 08 first.

> [!success] Green
> Replace the stub body below. Use a fixed four-byte **offset boundary** for this byte-only lesson. The storage in the tests comes from `arena_alloc` with alignment `16`, but the range start alone doesn't establish alignment for arbitrary types, and local byte allocations aren't individually rounded. See [Lesson 02 §4](02-arena-tutorial.md#4.%20Align%20the%20address,%20including%20the%20padding%20in%20the%20fit%20check) before adding typed allocations. This first version trusts the index and assumes the range fits; §§1.1–1.2 add one guard per failure.

```c file:memorymigration/memory/memory.c
/* ... inside memory_reserve_sub_arena ... */
    Memory *index = (Memory *)block.base;

    const size_t alignment = 4; /* Round the block-relative start to a multiple of four. */
    const size_t remainder = index->front % alignment;
    size_t padding = 0;
    if (remainder != 0) {
        padding = alignment - remainder;
    }

    /* Temporary: assumes a valid index and enough room before back (see §1.1). */
    const size_t start = index->front + padding;
    const size_t end = start + capacity;
    *result = (SubArena){.start = start, .capacity = capacity, .cursor = 0};
    index->front = end;
    return true;
```

The persistent range begins at `76 = 0x4C`, takes five bytes (`76–80`), and leaves `front = 81`. `81 % 4 = 1` byte past the previous boundary, so `4 − 1 = 3` padding bytes are needed. Scratch starts at `84 = 0x54`, uses eight bytes (`84–91`), and leaves `front = 92`. The padding is **not** part of either range. If the test reports scratch starting at `81`, check that you added padding to `start`, not to the requested capacity.

![One cell per byte: persistent spans five bytes from 0x4C, three padding bytes bring scratch to 0x54, and eight scratch bytes bring root front to 0x5C.](diagrams/sub-arena-ranges.svg)

Use the padding cells to predict the next test: if `back` stops at `0x5C`, is there room to reserve nine scratch bytes? The gap starts before the padding; only the eight bytes at `0x54`–`0x5B` are usable.

### 1.1 Count alignment padding against the gap

Append this case. Here `back = 92` stands in for the start of an occupied string pool; the test changes the cursor directly only to create a small remaining gap. With `front = 81`, subtract `3` padding bytes from the `11`-byte gap: exactly `8` bytes are usable, not `9`.

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.ReservesSeparateAlignedRanges ...

UTEST(SubArenas, CountsPaddingBeforeCheckingFit)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    Memory *index = (Memory *)block.base;
    SubArena persistent = {0};
    ASSERT_TRUE(memory_reserve_sub_arena(block, 5, &persistent));
    ASSERT_EQ(81u, index->front);
    /* Stand-in for an occupied string pool that starts at 92. */
    index->back = 92;
    SubArena scratch = {0};
    EXPECT_FALSE(memory_reserve_sub_arena(block, 9, &scratch));
    EXPECT_EQ(81u, index->front);
    EXPECT_EQ(92u, index->back);
    EXPECT_EQ(0u, scratch.capacity);
    ASSERT_TRUE(memory_reserve_sub_arena(block, 8, &scratch));
    EXPECT_EQ(84u, scratch.start);
    EXPECT_EQ(index->back, index->front);
}
```

> [!failure] Red
> The nine-byte request succeeds: scratch starts at `84`, and `front` moves to `93`, one byte past `back` (clang: `Expected : (81u) == (index->front)`, `Actual : 81 vs 93`). The later checks fail too, because the eight-byte request now starts after the bad one. Reservation writes no state bytes, so the overrun shows up only in the assertions.

> [!success] Green
> Insert the fit check after the padding calculation and before `start`. Run `build.exe`, then `out\memory_test.exe --filter=SubArenas.*` (POSIX: `out/memory_test '--filter=SubArenas.*'`): expect `[  PASSED  ] 2 tests.` If the nine-byte request still succeeds, check that you compare against `usable`, not `gap`.

```c file:memorymigration/memory/memory.c
/* ... inside memory_reserve_sub_arena, after the padding calculation ... */
    /* Temporary: assumes front <= back and padding <= gap (see §1.2). */
    const size_t gap = index->back - index->front;
    const size_t usable = gap - padding;
    if (capacity > usable) {
        return false;
    }

    const size_t start = index->front + padding;
/* ... keep end, the result, and the front update ... */
```

### 1.2 Reject each request the index can't honor

The remaining reservation tests share one helper. It initializes 320 real bytes from the arena, overwrites `front` and `back`, and can advertise a smaller `capacity`. Reservation only updates `front` and the result, so no red here writes state bytes.

The helper holds no assertions: utest's `ASSERT_*` and `EXPECT_*` write to the running test's own `utest_result` parameter, which exists only inside a `UTEST` body. It does the setup and the one call, reports the outcome through `reserved` and `result`, and returns the index so the test can check `front`. It returns `NULL` if the setup failed.

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.CountsPaddingBeforeCheckingFit ...

/* Initializes 320 real bytes, overwrites front and back, then reserves request
   bytes through a block that advertises advertised_capacity bytes. No assertions:
   utest's macros work only inside a UTEST body. Returns NULL if setup failed. */
static Memory *reserve_in_index(Arena *arena, size_t advertised_capacity,
                                size_t front, size_t back, size_t request,
                                bool *reserved, SubArena *result)
{
    const MemoryBlock storage = { .base = arena_alloc(arena, 320, 16), .capacity = 320 };
    if (storage.base == NULL || !memory_init(storage)) {
        return NULL;
    }
    Memory *index = (Memory *)storage.base;
    index->front = front;
    index->back = back;
    /* Same bytes, possibly a smaller advertised size. */
    const MemoryBlock advertised = { .base = storage.base, .capacity = advertised_capacity };
    *reserved = memory_reserve_sub_arena(advertised, request, result);
    return index;
}

UTEST(SubArenas, RejectsPaddingPastBack)
{
    Arena *arena = test_arena_reset();
    bool reserved = true;
    SubArena result = { .start = 99, .capacity = 99, .cursor = 99 };
    const Memory *index = reserve_in_index(arena, 320, 81, 82, 1, &reserved, &result);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(reserved);
    EXPECT_EQ(81u, index->front);
    EXPECT_EQ(99u, result.start);
}
```

> [!failure] Red
> The gap is one byte, but `81` needs three padding bytes. `1 − 3` wraps to a huge `usable`, and the one-byte range starts at `84` (clang: `Actual : 99 vs 84`).

> [!success] Green
> Replace the temporary comment and `usable` line. Rerun `SubArenas.*`: expect three passes.

```c file:memorymigration/memory/memory.c
    /* Temporary: assumes front <= back (see below). */
    const size_t gap = index->back - index->front;
    /* Subtract padding only after proving that it fits. */
    if (padding > gap) {
        return false;
    }
    const size_t usable = gap - padding;
```

Each remaining guard follows the same pattern. Append its test after the previous one, watch it fail, add the guard, and rerun the set.

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.RejectsPaddingPastBack ...

UTEST(SubArenas, RejectsZeroCapacity)
{
    Arena *arena = test_arena_reset();
    bool reserved = true;
    SubArena result = { .start = 99, .capacity = 99, .cursor = 99 };
    const Memory *index = reserve_in_index(arena, 320, 76, 320, 0, &reserved, &result);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(reserved);
    EXPECT_EQ(76u, index->front);
    EXPECT_EQ(99u, result.start);
}
```

> [!failure] Red
> The empty range succeeds at `76`. It would share its start with the next reservation, so two descriptors would claim the same offset.

> [!success] Green
> Add this guard as the first lines of the body. Expect four passes.

```c file:memorymigration/memory/memory.c
/* ... inside memory_reserve_sub_arena ... */
    if (capacity == 0) {
        return false;
    }
    Memory *index = (Memory *)block.base;
/* ... */
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.RejectsZeroCapacity ...

UTEST(SubArenas, RejectsFrontPastBack)
{
    Arena *arena = test_arena_reset();
    bool reserved = true;
    SubArena result = { .start = 99, .capacity = 99, .cursor = 99 };
    const Memory *index = reserve_in_index(arena, 320, 100, 90, 4, &reserved, &result);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(reserved);
    EXPECT_EQ(100u, index->front);
    EXPECT_EQ(99u, result.start);
}
```

> [!failure] Red
> `90 − 100` wraps to a huge gap, and the four-byte range starts at `100`.

> [!success] Green
> Replace the temporary comment above `gap` with this check. Expect five passes.

```c file:memorymigration/memory/memory.c
    /* Check the order before subtracting so size_t cannot wrap. */
    if (index->front > index->back) {
        return false;
    }
    const size_t gap = index->back - index->front;
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.RejectsFrontPastBack ...

UTEST(SubArenas, RejectsFrontInsideIndex)
{
    Arena *arena = test_arena_reset();
    bool reserved = true;
    SubArena result = { .start = 99, .capacity = 99, .cursor = 99 };
    const Memory *index = reserve_in_index(arena, 320, 0, 320, 4, &reserved, &result);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(reserved);
    EXPECT_EQ(0u, index->front);
    EXPECT_EQ(99u, result.start);
}
```

> [!failure] Red
> `front = 0` places the new range over the index, starting at byte `0`.

> [!success] Green
> Insert directly after `Memory *index = ...`. Expect six passes.

```c file:memorymigration/memory/memory.c
    /* Ranges start after the index and the Lesson 08 regions. */
    if (index->front < sizeof(Memory)) {
        return false;
    }
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.RejectsFrontInsideIndex ...

UTEST(SubArenas, RejectsBlockSmallerThanIndex)
{
    Arena *arena = test_arena_reset();
    bool reserved = true;
    SubArena result = { .start = 99, .capacity = 99, .cursor = 99 };
    /* Advertise one byte less than Memory; the real 320 bytes keep the red safe. */
    const Memory *index = reserve_in_index(arena, sizeof(Memory) - 1, 128, 320, 4, &reserved, &result);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(reserved);
    EXPECT_EQ(128u, index->front);
    EXPECT_EQ(99u, result.start);
}
```

> [!failure] Red
> The function reads `front = 128` and `back = 320` from the real storage even though the block claims only `63` bytes, and the range starts at `128`.

> [!success] Green
> Insert this check **before** `Memory *index = ...`. It also makes the header read safe. Expect seven passes.

```c file:memorymigration/memory/memory.c
    if (block.capacity < sizeof(Memory)) {
        return false;
    }
    Memory *index = (Memory *)block.base;
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.RejectsBlockSmallerThanIndex ...

UTEST(SubArenas, RejectsBackPastCapacity)
{
    Arena *arena = test_arena_reset();
    bool reserved = true;
    SubArena result = { .start = 99, .capacity = 99, .cursor = 99 };
    const Memory *index = reserve_in_index(arena, 256, 128, 300, 4, &reserved, &result);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(reserved);
    EXPECT_EQ(128u, index->front);
    EXPECT_EQ(99u, result.start);
}
```

> [!failure] Red
> `back = 300` lies past the advertised `256` bytes, so a later reservation could reach past the block. This one succeeds at `128`.

> [!success] Green
> Insert directly after `Memory *index = ...`, before the `front` checks. Expect eight passes.

```c file:memorymigration/memory/memory.c
    if (index->back > block.capacity) {
        return false;
    }
```

A test for a null `base` can't go red safely: without a guard, the function dereferences a null pointer. Add the guard and its test together, then prove the test watches that guard with a mutation check.

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.RejectsBackPastCapacity ...

UTEST(SubArenas, RejectsNullBlock)
{
    const MemoryBlock block = { .base = NULL, .capacity = 320 };
    SubArena result = { .start = 99, .capacity = 99, .cursor = 99 };
    EXPECT_FALSE(memory_reserve_sub_arena(block, 4, &result));
    EXPECT_EQ(99u, result.start);
}
```

```c file:memorymigration/memory/memory.c
/* ... inside memory_reserve_sub_arena, first lines ... */
    if (!block.base) {
        return false;
    }
/* ... keep the zero-capacity and block-size checks ... */
```

> [!success] Green
> Rerun `SubArenas.*`: expect nine passes. **Mutation check:** temporarily change this guard's `return false;` to `return true;`. `RejectsNullBlock` fails at `EXPECT_FALSE` without touching memory. Restore it.

The body now checks, top to bottom: null block, zero capacity, block smaller than `Memory`, `back` past capacity, `front` inside the index, `front` past `back`, padding past the gap, and the requested capacity. `result` is the caller's responsibility; the helper doesn't check it.

**Common failure.** A test fails at `ASSERT_TRUE(index != NULL)`: the helper's setup failed. The usual cause is passing `advertised` to `memory_init` instead of `storage`; with `sizeof(Memory) - 1` advertised, `memory_init` refuses the block. Initialize the full 320 bytes; only the reservation sees the smaller capacity.

## 2. Bump the local cursor, not the root cursor

Add this declaration directly after `memory_reserve_sub_arena` in `memory.h`:

```c file:memorymigration/memory/memory.h
/* ... existing memory_reserve_sub_arena declaration ... */
bool sub_arena_take(SubArena *arena, size_t bytes, size_t *offset);
```

Add a compiling stub in `memory.c` immediately after the reservation helper. This function receives an authentic, previously reserved descriptor, not untrusted metadata; it deliberately doesn't receive or change the root index.

```c file:memorymigration/memory/memory.c
/* ... existing memory_reserve_sub_arena ... */
bool sub_arena_take(SubArena *arena, size_t bytes, size_t *offset)
{
    (void)arena;
    (void)bytes;
    (void)offset;
    return false;
}
/* ... existing copy_field ... */
```

The parameter is called `arena` like Lesson 02's, but it's a `SubArena *`, not an `Arena *`: an offset range, not a pointer range.

Append this case. Each successful call returns a **block-relative** offset; only the descriptor's `cursor` is local. The marker fixture makes the distinction visible: the first scratch allocation has offset `84` but leaves cursor `3`.

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas cases ...

UTEST(SubArenas, AllocatesWithoutMovingOtherCursors)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;
    SubArena persistent = {0};
    SubArena scratch = {0};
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
```

> [!failure] Red
> `AllocatesWithoutMovingOtherCursors` fails at the first `sub_arena_take` (`Expected : true`, `Actual : false`).

> [!success] Green
> Replace the stub body. The test's last request needs the local fit check, so include it now. Rerun `SubArenas.*`: expect ten passes.

```c file:memorymigration/memory/memory.c
/* ... inside sub_arena_take ... */
    /* Temporary: assumes cursor <= capacity (see §2.1). */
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

### 2.1 Reject an empty take and a corrupt cursor

These tests need no block, so they don't touch the test arena: `sub_arena_take` only reads and updates the descriptor.

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.AllocatesWithoutMovingOtherCursors ...

UTEST(SubArenas, TakeRejectsZeroBytes)
{
    SubArena scratch = { .start = 84, .capacity = 8, .cursor = 0 };
    size_t offset = 99;
    EXPECT_FALSE(sub_arena_take(&scratch, 0, &offset));
    EXPECT_EQ(99u, offset);
}
```

> [!failure] Red
> The empty take succeeds with offset `84` (clang: `Actual : 99 vs 84`), the same offset the next real allocation will get.

> [!success] Green
> Add the guard as the first lines of the body. Expect eleven passes.

```c file:memorymigration/memory/memory.c
/* ... inside sub_arena_take ... */
    if (bytes == 0) {
        return false;
    }
/* ... keep the local fit check and the rest ... */
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas.TakeRejectsZeroBytes ...

UTEST(SubArenas, TakeRejectsCursorPastCapacity)
{
    SubArena scratch = { .start = 84, .capacity = 8, .cursor = 9 };
    size_t offset = 99;
    EXPECT_FALSE(sub_arena_take(&scratch, 1, &offset));
    EXPECT_EQ(99u, offset);
    EXPECT_EQ(9u, scratch.cursor);
}
```

> [!failure] Red
> `8 − 9` wraps to a huge `local_remaining`, so the take succeeds at `84 + 9 = 93`, outside the range, and the cursor becomes `10`.

> [!success] Green
> Replace the temporary comment above `local_remaining` with this check. Expect twelve passes.

```c file:memorymigration/memory/memory.c
    /* Check the cursor before subtracting so size_t cannot wrap. */
    if (arena->cursor > arena->capacity) {
        return false;
    }
    const size_t local_remaining = arena->capacity - arena->cursor;
```

## 3. Observe why a persistent reference must not point into scratch

Append this final case. It keeps the persistent offset from `persistent` while the scratch offset stays inside the temporary phase. This is a lifetime convention, not a property that `size_t` can enforce. The saved scratch offset in the test is used only to compare addresses numerically and prove reuse, never to read expired data. It's Lesson 03 §3.3's dangling frame pointer again, as an offset into the engine block.

```c file:memorymigration/memory_test/memory_test.c
// ... existing SubArenas cases ...

UTEST(SubArenas, ScratchReuseDoesNotOverwritePersistentBytes)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;
    SubArena persistent = {0};
    SubArena scratch = {0};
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
    scratch.cursor = 0; /* End the phase: all preceding scratch allocations expire. */

    size_t reused_scratch = 0;
    ASSERT_TRUE(sub_arena_take(&scratch, 1, &reused_scratch));
    ASSERT_LT(reused_scratch, block.capacity);
    EXPECT_EQ(first_scratch, reused_scratch);
    block.base[reused_scratch] = 99;
    EXPECT_EQ(42, block.base[saved_offset]);
    EXPECT_EQ(1u, persistent.cursor);
    EXPECT_EQ(root_front, index->front);
}
```

This test passes on its first run: it adds no new behavior, it pins the separation the earlier tests built. **Mutation check:** in `memory_reserve_sub_arena`, temporarily comment out `index->front = end;` (the compiler warns that `end` is unused). Both ranges now start at `76`, so the scratch write of `99` lands on the persistent byte and `EXPECT_EQ(42, block.base[saved_offset])` fails (clang: `Actual : 42 vs 99`). `ReservesSeparateAlignedRanges`, `CountsPaddingBeforeCheckingFit`, and `AllocatesWithoutMovingOtherCursors` fail too. Every write stays inside the 256-byte block. Restore the line.

## What you proved

All thirteen `SubArenas` tests should pass. Resetting scratch doesn't free any root bytes or clear the scratch range; it makes those bytes available for a new use. A saved scratch offset can still be in bounds and yet refer to a different object. Only publish offsets from the persistent range to long-lived state. This lesson proves the allocation boundaries and the reason for the lifetime rule; enforcing it with distinct reference types is a separate design step.

**Predict, then verify.** In `SubArenas.ScratchReuseDoesNotOverwritePersistentBytes`, temporarily skip `scratch.cursor = 0`. Predict which assertion changes: the second scratch offset is now one byte later (clang: `Actual : 84 vs 85` at `EXPECT_EQ(first_scratch, reused_scratch)`), but the persistent marker is still `42` and root `front` still doesn't move. Rerun, then restore the reset and check that all thirteen cases pass.

**Next:** [12 · Lexer](12-lexer-tutorial.md) starts the `.mem` generator. Revisit sub-arenas before [15 · Array migration](15-array-migration-tutorial.md).
