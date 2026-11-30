# 03 · Build an arena one allocation rule at a time

> [!info] What you'll accomplish
> 📦 **Allocate** bytes from a caller-owned arena.
>
> 📏 **Align** allocations and keep the cursor unchanged when a request does not fit.

After [the memory index](02-memory-index-tutorial.md), use the same Google Test solution (`memorymigration/memorymigration.slnx`, **Debug | x64**). No Windows pages or console demo are needed.

**Where this fits in migration.** The live-layout helper in Step 02a can borrow a table while its producer stays loaded. A DLL snapshot in Step 06 can't: the host must keep the copied tables and names after unload. An arena lets the host lend aligned slices of one buffer and reclaim them together. This lesson tests the slice-allocation rules; the DLL snapshot will use the same `Arena` descriptor, not the engine's state index.

## 1. Return one byte and advance the cursor

Use the checked-in `memorymigration/memory/arena.c` and `arena.h` if they're already part of `memory.lib`. The fences use scratch paths for a fresh exercise: in that case, create `arena-lab` outside the repository, add `arena-lab/arena.c` to `memory_tests` as an Existing Item (`/TC`, no precompiled header), and add the lab to its include paths. Don't compile a second copy alongside the library's arena. Later, Step 05 uses the header from `arena-lab`; if you're using the library implementation, copy just its header there when you reach that step. The header should have this shape:

```c file:arena-lab/arena.h
#ifndef ARENA_H
#define ARENA_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned char *base;
    size_t capacity;
    size_t used;
} Arena;

void arena_init(Arena *arena, void *memory, size_t capacity);
void *arena_alloc(Arena *arena, size_t size, size_t alignment);

#ifdef __cplusplus
}
#endif
#endif
```

In `arena-lab/arena.c`, build a stub that does not lend any memory yet:

```c file:arena-lab/arena.c
#include "arena.h"
#include <stdint.h>

void arena_init(Arena *arena, void *memory, size_t capacity)
{
    *arena = (Arena){.base = memory, .capacity = capacity, .used = 0};
}

void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    (void)arena;
    (void)size;
    (void)alignment;
    return NULL;
}
```

Create `memorymigration/memory_test/arena_test.cpp` in `memory_tests`:

```c file:memorymigration/memory_test/arena_test.cpp
#include "pch.h"
#include "arena.h"
#include <stdint.h>

TEST(Arena, LendsOneByte)
{
    unsigned char bytes[8];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    ASSERT_EQ((void *)bytes, arena_alloc(&arena, 1, 1));
    EXPECT_EQ(1u, arena.used);
}
```

> [!failure] Red
> Build and run `Arena.LendsOneByte` in Test Explorer. The returned pointer is null.

> [!success] Green
> Replace the body of `arena_alloc` with these lines. The fixture guarantees that the request fits; the next case will challenge that assumption. Pass `Arena *` because advancing `used` must update the caller's cursor.

```c file:arena-lab/arena.c
void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    (void)alignment;
    unsigned char *result = arena->base + arena->used;
    arena->used += size;
    return result;
}
```

Rerun the case; expect one pass.

## 2. Keep the cursor unchanged on failure

Append to `arena_test.cpp`:

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing Arena.LendsOneByte test)

TEST(Arena, OversizedRequestDoesNotConsumeSpace)
{
    unsigned char bytes[8];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    ASSERT_TRUE(arena_alloc(&arena, 7, 1) != NULL);
    /* Request more than the remaining byte, not more than total capacity. */
    EXPECT_TRUE(arena_alloc(&arena, 2, 1) == NULL);
    EXPECT_EQ(7u, arena.used);
}
```

> [!failure] Red
> The allocator returns a non-null pointer and advances past capacity. The test never dereferences it.

> [!success] Green
> Insert the following guard before calculating `result`. Using subtraction avoids forming an overflowing end offset. Rerun `Arena`; expect two passes.

```c file:arena-lab/arena.c
void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    // ... (keep (void)alignment here for now)

    const size_t bytes_remaining = arena->capacity - arena->used;
    if (size > bytes_remaining) {
        return NULL;
    }

    // ... (keep the pointer calculation, cursor update, and return)
}
```

## 3. Align the address, including the padding in the fit check

An arena doesn't search for a free slot. The caller gives it one contiguous buffer, `base` points to the start, `capacity` tells it how many bytes it may use, and `used` tells it where to try the next allocation. The allocator gets to be this simple because it never frees individual slices. Its only choice is whether the next request fits at or after `base + used`.

![One byte per cell. After three occupied bytes, skip five padding bytes to return base + 0x08. An eight-byte payload fits through 0x0F only when capacity is 16; with capacity 15, used stays at 3.](diagrams/arena-bump.svg)

With an eight-byte-aligned base, `used = 3` puts the cursor three bytes past an alignment boundary. Skip five bytes to reach the next boundary, then check whether the eight requested bytes fit. **The returned pointer marks the start of the new slice; the updated `used` marks its end.** When only 15 bytes are available, the last byte of that slice would be outside the arena. Return `NULL` before changing `used`.

The grid is drawn for this lesson’s test fixture. See [References and further reading](#References%20and%20further%20reading) for a pointer-based version of the same allocator and an explanation of grouping allocations by lifetime.

In `alignas(8) unsigned char bytes[16];`, [`alignas(8)`](https://eel.is/c++draft/dcl.align) tells the C++ compiler to place the **start of the array** at an address divisible by 8. The array still holds 16 consecutive one-byte elements. It doesn't add padding between elements or make every element 8-byte-aligned.

The test needs that guarantee so it can predict an exact offset. If `bytes` starts at address `0x20`, the first allocation uses three bytes and leaves the cursor at `0x23`. The next 8-byte boundary is `0x28`: skip five bytes and return `bytes + 8`. Without `alignas(8)`, an `unsigned char` array might start at `0x21`; then the same boundary would be `bytes + 7`, and `bytes + 8` would be the wrong expectation.

Append the tests to `arena_test.cpp`. The two `8`s serve different purposes: `alignas(8)` controls where the **test buffer** starts, while the last argument to `arena_alloc(&arena, 8, 8)` controls where the **returned slice** starts. Only the C++ fixture uses `alignas`; the C99 allocator computes padding from the actual address and does not assume the caller aligned the buffer.

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing Arena.OversizedRequestDoesNotConsumeSpace test)

TEST(Arena, PadsTheNextSlice)
{
    alignas(8) unsigned char bytes[16];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    ASSERT_EQ((void *)bytes, arena_alloc(&arena, 3, 1));
    EXPECT_EQ((void *)(bytes + 8), arena_alloc(&arena, 8, 8));
    EXPECT_EQ(sizeof(bytes), arena.used);
}

TEST(Arena, RejectsWhenOnlyPaddingMakesItTooLarge)
{
    alignas(8) unsigned char bytes[16];
    Arena arena;
    arena_init(&arena, bytes, 15);
    ASSERT_TRUE(arena_alloc(&arena, 3, 1) != NULL);
    EXPECT_TRUE(arena_alloc(&arena, 8, 8) == NULL);
    EXPECT_EQ(3u, arena.used);
}
```

> [!failure] Red
> Run the alignment case first: the allocator returns byte three. The padding case also fails because the allocator checks only the payload size.

**First, check that the requested alignment is a power of two.** This arena serves C objects, and [C11 §6.2.8 ¶4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf) requires valid object alignment values to be powers of two. Our API accepts positive powers of two as byte-boundary requests; that doesn't mean the compiler supports every one as a type's alignment. The padding formula itself works for any positive divisor: `6` is rejected by the API contract, not by the math.

Reject zero before running the bit test: without that guard, zero would also give an AND result of zero. A nonzero power of two has exactly one set bit. Subtracting one clears that bit and sets the lower bits. So `8` gives `1000 & 0111 = 0000` (accept), while `6` gives `0110 & 0101 = 0100` (reject). Compare the result to zero before storing it in `is_power_of_two`, so the Boolean is `true` exactly when its name says it should be.

![Bitwise AND compares the binary digits in each column. Eight and seven share no set bits, so eight passes. Six and five share the four’s bit, so six fails.](diagrams/arena-alignment-bits.svg)

**Then, compute padding from the actual address.** With three bytes used, a base at `32` (`0x20`) puts the cursor at `35` (`0x23`). Dividing by `8` leaves remainder `3`, so skip `8 - 3 = 5` bytes to reach `40` (`0x28`). A base at `33` (`0x21`) with the same three bytes used puts the cursor at `36` (`0x24`), so skip only `8 - 4 = 4` bytes. Using only `used` would incorrectly skip five bytes in both cases. If the cursor remainder is zero, skip nothing. This target provides `uintptr_t` for converting a pointer to an integer and back ([C99 §7.18.1.4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)); the code uses the integer to compute padding and keeps the pointer for byte arithmetic.

![Absolute address byte grids. With three bytes used, a base at 0x20 needs five padding bytes; a base at 0x21 needs four. Both reach the next aligned address, 0x28.](diagrams/arena-alignment-address.svg)

> [!success] Green
> In `arena-lab/arena.c`, add `#include <stdbool.h>` after `#include <stdint.h>`, then replace `arena_alloc` with the implementation below and rerun the alignment and padding tests. `bool` and `<stdbool.h>` are available in C99; only the cited object-alignment rule is from C11.

```c file:arena-lab/arena.c
// ... (keep the includes and arena_init; replace arena_alloc below)

void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    if (size == 0 || alignment == 0) {
        return NULL;
    }
    const bool is_power_of_two = (alignment & (alignment - 1)) == 0;
    if (!is_power_of_two) {
        return NULL;
    }

    const size_t bytes_remaining = arena->capacity - arena->used;
    unsigned char *cursor = arena->base + arena->used;
    const uintptr_t cursor_address = (uintptr_t)cursor;
    const size_t remainder = cursor_address % alignment;
    size_t padding = 0;
    if (remainder != 0) {
        padding = alignment - remainder;
    }

    /* Subtract padding only after proving that it fits. */
    if (padding > bytes_remaining) {
        return NULL;
    }
    const size_t bytes_after_padding = bytes_remaining - padding;
    if (size > bytes_after_padding) {
        return NULL;
    }

    unsigned char *aligned_start = cursor + padding;
    arena->used += padding;
    arena->used += size;
    return aligned_start;
}
```

Run the `Arena` group: expect four passes. If the last fit check fails, trace the request as `3 used + 5 padding + 8 payload`, which fits 16 bytes but not 15.

## Review

The caller owns the backing allocation. Don't free individual slices or keep pointers after their backing block is released. A Windows host can later supply committed pages from [`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc); none of the allocator logic needs to change. For C11 typed allocations use `_Alignof(Type)`; use `__alignof(Type)` for the MSVC-specific alternative.

**Predict, then verify.** Make a temporary variation of `Arena.PadsTheNextSlice`: use `alignas(8) unsigned char bytes[17]`, start the arena at `bytes + 1` with capacity `16`, and expect the first three-byte allocation at `bytes + 1`. Before rerunning, predict the next pointer and `used`. The eight-byte request still returns `bytes + 8`, but now it takes only four padding bytes, so `used` is `15`, not `16`. Restore the original test and rerun the group.

Next: [04 · Lexer](04-lexer-tutorial.md). Keep `arena.h` available for [Step 05](05-c-codegen-tutorial.md#5.%20Emit%20the%20tables%20and%20shared%20API). The DLL snapshot uses the same `base`, `capacity`, and `used` descriptor with an aligned, empty buffer owned by the host. The size query counts every row, alignment gap, and copied name. The fill works with a local cursor and publishes `used` only on success; on `false`, its separate `Error *` output explains the failure without borrowing any memory from the DLL.

## References and further reading

- Chris Wellons, [Arena allocator tips and tricks](https://nullprogram.com/blog/2023/09/27/) — compare the alignment, fit check, and cursor update. Wellons advances a `beg` pointer; this lesson keeps `base` fixed and advances the `used` offset.
- Ryan Fleury, [Untangling Lifetimes: The Arena Allocator](https://www.rfleury.com/p/untangling-lifetimes-the-arena-allocator) — explains why grouping allocations by lifetime lets you reclaim them together instead of freeing each slice individually.
