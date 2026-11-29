# 03 · Build an arena one allocation rule at a time

> [!info] What you'll accomplish
> 📦 **Allocate** bytes from a caller-owned arena.
>
> 📏 **Align** allocations and keep the cursor unchanged when a request does not fit.

After [the memory index](02-memory-index-tutorial.md), build an allocator that lends slices of one caller-owned block. Start with one byte. Add alignment only after an odd-size request demonstrates that the next address can be wrong. No Windows pages or console demo are needed.

## 1. Return one byte and advance the cursor

Create `arena-lab` outside the repository. Add `arena-lab/arena.c` to `memory_tests` as an Existing Item, using C (`/TC`) and no precompiled header. Add the scratch directory to the project's include paths. In `arena-lab/arena.h` write:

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

Append to `arena_test.cpp`. Force a known 8-byte-aligned starting address with C++'s `alignas` **only in the test fixture**. The allocator remains C. After three bytes the next aligned position is byte eight.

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

> [!success] Green
> Replace `arena_alloc` with the implementation below. Compute padding from the actual address, not just `used`, because the caller may supply a base that is not aligned for the requested type. On this target `uintptr_t` supports the pointer round trip ([C99 §7.18.1.4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). The allocator accepts powers of two as alignments. In binary a power of two has one set bit: `8` is `1000`. Subtracting one gives `0111`, so the two values share no set bits. A number such as `6` (`0110`) shares a set bit with `5` (`0101`), so reject it. Reject zero before subtracting one. For the address check, imagine the aligned base is at address `32` and three bytes are used: address `35` has remainder `3` when divided by `8`. Skip `8 - 3 = 5` bytes to reach address `40`. If the remainder is zero, skip nothing.

```c file:arena-lab/arena.c
// ... (keep the includes and arena_init; replace arena_alloc below)

void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    if (size == 0 || alignment == 0) {
        return NULL;
    }
    const size_t one_below_alignment = alignment - 1;
    const size_t shared_bits = alignment & one_below_alignment;
    if (shared_bits != 0) {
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

Next: [04 · Lexer](04-lexer-tutorial.md).
