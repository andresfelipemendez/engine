# 02 · Build an arena one allocation rule at a time

> [!info] What you'll accomplish
> 📦 **Allocate** bytes from a caller-owned arena.
>
> 📏 **Align** allocations and keep the cursor unchanged when a request does not fit.
>
> 🔁 **Port** your Google Test arena tests to C99 `utest` and run them with `build`.

**Prerequisites.** Finish [00 · Bootstrap](00-bootstrap-tutorial.md) and [01 · Platform layer](01-platform-layer-tutorial.md). `build.exe` (Windows) or `./build` (POSIX) compiles and runs the test program, and the `Platform.*` tests pass. Run every command from the repository root: on Windows in the x64 Native Tools Command Prompt, on POSIX in any terminal with `cc`.

## Where this fits

Lesson 01 gave the engine pages: `reserve_pages` and `commit_pages` return one large block of usable bytes. Nothing in that block says where one object ends and the next begins. An arena does: it lends aligned slices of a buffer it doesn't own and reclaims them all at once, when its owner resets or releases the buffer.

The rest of the roadmap uses that one descriptor everywhere. [Lesson 03](03-lifetimes-tutorial.md) splits a single page reservation into a lifetime arena and a frame arena, then builds the shared test arena every later test takes memory from. The parser in [Lesson 13](13-c-codegen-tutorial.md) receives an arena. The DLL snapshot in [Lesson 14](14-dll-migration-tutorial.md) copies tables and names into a host-owned arena, so they survive after the DLL unloads.

This lesson tests only the slice-allocation rules. The arena doesn't care where its bytes came from, so these tests back it with small arrays on the stack. The shared test arena arrives in Lesson 03, and it's built on this `arena_alloc`.

## Add the arena to the build

The builder compiles an explicit file list (Lesson 00 §4), so a new source file does nothing until you list it. Open `build.c`. Lesson 01 left the list in the `COMPILE_TESTS` macro, one quoted path per line. In **both** branches, add two lines directly after the `platform_test.c` line: the test file, then the library file it tests.

```c file:build.c
#ifdef _WIN32
// ... existing TEST_EXE and COMPILE_TESTS lines through platform_test.c ...
    " memorymigration\\memory_test\\platform_test.c"                      \
    " memorymigration\\memory_test\\arena_test.c"                         \
    " memorymigration\\memory\\arena.c"                                   \
// ... existing msvc.c line ...
#else
// ... existing TEST_EXE and COMPILE_TESTS lines through platform_test.c ...
    " memorymigration/memory_test/platform_test.c"                        \
    " memorymigration/memory_test/arena_test.c"                           \
    " memorymigration/memory/arena.c"                                     \
// ... existing posix.c line ...
#endif
```

The `// ...` lines mark code you keep; don't type them into the macro. Two details make these lines work:

- **Each string starts with a space.** Adjacent string literals are joined into one string with nothing in between ([C99 §6.4.5 ¶4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). Without the leading space, the compiler receives one path glued to the next.
- **Every line of the macro except the last ends with `\`.** If `platform_test.c` was the last line, add a `\` to it, and leave none on your new last line.

`arena.c` lives in `memorymigration/memory/`, so the test program compiles it as a library file. The `-I memorymigration/memory` flag (`/I` on MSVC) lets `arena_test.c` write `#include "arena.h"`. Lesson 04 moves this list into `builder.c`; for now, edit the macro.

Because `build.c` changed, rerun the bootstrap script once: `build.bat` on Windows or `./build.sh` on POSIX. After that, run `build.exe` or `./build` as usual.

**Running only the arena tests.** `build` runs every test. To see just this lesson's tests after a build, run the test program with a filter:

```bat
out\memory_test.exe --filter=Arena.*
```

```sh
out/memory_test --filter='Arena.*'
```

Quote the filter in zsh or bash: unquoted, zsh tries to expand `Arena.*` as a file pattern and stops with `no matches found`. The program exits with a nonzero status when any test fails: `utest` returns the number of failed tests.

## Porting your Google Test arena tests

Skip this section if you have no `arena_test.cpp`. If you worked through the old Visual Studio version of this lesson, you have `memorymigration/memory_test/arena_test.cpp` with three tests and a finished `memorymigration/memory/arena.c`. Port them before §1:

1. **Rename the test file.** `git mv memorymigration/memory_test/arena_test.cpp memorymigration/memory_test/arena_test.c`.
2. **Swap the includes.** Replace `#include "pch.h"` with `#include "utest.h"`. Keep `#include "arena.h"` and `#include <stdint.h>`.
3. **Rename the test macro.** `TEST(Arena, Name)` becomes `UTEST(Arena, Name)`. `ASSERT_EQ`, `EXPECT_EQ`, `ASSERT_TRUE`, and `EXPECT_TRUE` keep their names and argument order. Your file has no `<<` messages; if you add one later, use a `_MSG` variant instead.
4. **Replace `alignas(8)`.** `alignas` is C++ (and C11's `_Alignas`), not C99. In `PadsTheNextSlice`, replace `alignas(8) unsigned char bytes[16];` with the `AlignedBytes16` union from §4 and change `bytes` to `storage.bytes`.
5. **Clean up `arena.h`.** Delete the `#ifdef __cplusplus` / `extern "C" {` block and its closing `}` block: nothing compiles this header as C++ any more. Rename the parameter in `void* arena_alloc(Arena* arena, size_t I, size_t alignment);` from `I` to `size`, the name the definition uses.
6. **Fix three things in `arena.c`.** Each one was hidden by MSVC and shows up under clang:
   - Add `#include <stdint.h>`. `uintptr_t` is declared there. MSVC's headers happen to define it anyway, so the old project compiled; clang stops with `error: unknown type name 'uintptr_t'`.
   - Change `signed char* aligned_start` to `unsigned char *aligned_start`. The cursor is `unsigned char *`. Clang warns `-Wpointer-sign`, and MSVC at `/W4` warns [C4057](https://learn.microsoft.com/en-us/cpp/error-messages/compiler-warnings/compiler-warning-level-4-c4057) (`'signed char *' differs in indirection to slightly different base types`).
   - Delete `#include <stdarg.h>`. Nothing in the file uses variable arguments.
7. **Add the files to `build.c`** as in [Add the arena to the build](#Add%20the%20arena%20to%20the%20build), rerun the bootstrap script, and run `out\memory_test.exe --filter=Arena.*`. Expect `[  PASSED  ] 3 tests.`

These three tests pass on their first run, so check that they can fail. In `arena_alloc`, temporarily delete `arena->used += padding;` and rerun. `Arena.PadsTheNextSlice` should fail at its last check (clang prints `Actual : 16 vs 11`), because the pointer still skips the padding but the cursor doesn't. Restore the line.

Your `arena.c` combines two guards in `if (size == 0 || alignment == 0)`. Split them into two `if` statements now, matching §3 and §5.2, so each rule has its own red. Then read §1 and §2 for the reasoning behind the tests you already have, and add the remaining tests from §3 onward. Each section tells you how to watch an existing guard fail.

## 1. Return one byte and advance the cursor

Open `memorymigration/memory/arena.h`, or create it if you're starting fresh. It declares the descriptor and the two functions this lesson tests. Replace the whole file:

```c file:memorymigration/memory/arena.h
#ifndef ARENA_H
#define ARENA_H

#include <stddef.h>

typedef struct {
    unsigned char *base;
    size_t capacity;
    size_t used;
} Arena;

void arena_init(Arena *arena, void *memory, size_t capacity);
void *arena_alloc(Arena *arena, size_t size, size_t alignment);

#endif
```

The caller owns the bytes. `arena_init` only records where they start (`base`), how many the arena may use (`capacity`), and where the next allocation goes (`used`). There's no `extern "C"` block: every file that includes this header is C.

In `memorymigration/memory/arena.c`, use this stub only if you're starting before `arena_alloc` exists. If you ported a finished `arena.c`, keep it.

```c file:memorymigration/memory/arena.c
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

The stub compiles and links, so the first red comes from an assertion, not from the linker. Create the test file:

```c file:memorymigration/memory_test/arena_test.c
#include "utest.h"
#include "arena.h"
#include <stdint.h>

UTEST(Arena, LendsOneByte)
{
    unsigned char bytes[8];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    /* ASSERT: the cursor check below means nothing if no slice came back. */
    ASSERT_EQ((void *)bytes, arena_alloc(&arena, 1, 1));
    EXPECT_EQ(1u, arena.used);
}
```

`bytes` lives on the stack for the duration of the test, which is exactly as long as the arena that borrows it.

> [!failure] Red
> Run `build.exe` (or `./build`), then `out\memory_test.exe --filter=Arena.*`. The returned pointer is null. Under clang:
>
> ```text
> [ RUN      ] Arena.LendsOneByte
> memorymigration/memory_test/arena_test.c:11: Failure
>   Expected : ((void *)bytes) == (arena_alloc(&arena, 1, 1))
>     Actual : 0x… vs 0x0
> [  FAILED  ] Arena.LendsOneByte (…ns)
> ```
>
> MSVC prints only `memorymigration\memory_test\arena_test.c:11: Failure (Expected == Actual)`, without the values (Lesson 00 §2). Line numbers depend on your file. If the filtered run prints `Running 0 test cases`, the builder didn't compile `arena_test.c`: check both branches of `build.c`, then rerun the bootstrap script.

> [!success] Green
> Replace the body of `arena_alloc` with these lines. The fixture guarantees that the request fits; the next case will challenge that assumption. Pass `Arena *` because advancing `used` must update the caller's cursor.

```c file:memorymigration/memory/arena.c
void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    (void)alignment;
    unsigned char *result = arena->base + arena->used;
    arena->used += size;
    return result;
}
```

Run `build.exe`; the filtered run prints `[  PASSED  ] 1 tests.`

## 2. Keep the cursor unchanged on failure

Append to `arena_test.c`:

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.LendsOneByte test ...

UTEST(Arena, OversizedRequestDoesNotConsumeSpace)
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
> Run `build.exe` and the filtered tests. The allocator returns a non-null pointer and advances past capacity: clang prints `Expected : true` / `Actual : false` for the null check, then `Actual : 7 vs 9` for `used`. The test never dereferences that pointer, so this is a plain assertion failure.

> [!success] Green
> Insert the following guard before calculating `result`. Using subtraction avoids forming an overflowing end offset. Rerun; expect `[  PASSED  ] 2 tests.` If `used` is still `9`, the guard is below the cursor update: it has to run before `used` changes.

```c file:memorymigration/memory/arena.c
void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    // ... keep (void)alignment here for now ...

    const size_t bytes_remaining = arena->capacity - arena->used;
    if (size > bytes_remaining) {
        return NULL;
    }

    // ... keep the pointer calculation, cursor update, and return ...
}
```

## 3. Reject a zero alignment before dividing by it

The next section computes padding with `address % alignment`. Dividing by zero is undefined behavior ([C99 §6.5.5 ¶5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), so a test that passes `0` after that change could crash instead of failing an assertion. Write the test now, while the allocator still ignores `alignment`: the red is an ordinary wrong return value.

Append to `arena_test.c`:

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.OversizedRequestDoesNotConsumeSpace test ...

UTEST(Arena, RejectsZeroAlignment)
{
    unsigned char bytes[8];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    EXPECT_TRUE(arena_alloc(&arena, 1, 0) == NULL);
    EXPECT_EQ(0u, arena.used);
}
```

> [!failure] Red
> Run `build.exe` and the filtered tests. The allocator returns `bytes` and `used` becomes `1` (clang: `Actual : 0 vs 1`).

> [!success] Green
> Replace `(void)alignment;` with the guard below, keep the rest of the body, and rerun: expect `[  PASSED  ] 3 tests.`

```c file:memorymigration/memory/arena.c
void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    /* Section 4 divides by alignment; reject zero before that line exists. */
    if (alignment == 0) {
        return NULL;
    }

    // ... keep the remaining-bytes check, pointer calculation, cursor update, and return ...
}
```

If you ported a finished `arena.c`, this test passes on its first run, and you can't safely watch it fail. Deleting the guard from finished code reaches `% 0`: undefined behavior, which may crash the test program rather than fail an assertion. This is the one guard whose red only exists in the order this lesson builds it.

## 4. Align the address, including the padding in the fit check

An arena doesn't search for a free slot. The caller gives it one contiguous buffer, `base` points to the start, `capacity` tells it how many bytes it may use, and `used` tells it where to try the next allocation. The allocator gets to be this simple because it never frees individual slices. Its only choice is whether the next request fits at or after `base + used`.

![One byte per cell. After three occupied bytes, skip five padding bytes to return base + 0x08. An eight-byte payload fits through 0x0F only when capacity is 16; with capacity 15, used stays at 3.](diagrams/arena-bump.svg)

With an eight-byte-aligned base, `used = 3` puts the cursor three bytes past an alignment boundary. Skip five bytes to reach the next boundary, then check whether the eight requested bytes fit. **The returned pointer marks the start of the new slice; the updated `used` marks its end.** When only 15 bytes are available, the last byte of that slice would be outside the arena. Return `NULL` before changing `used`.

The grid is drawn for this lesson's test fixture. See [References and further reading](#References%20and%20further%20reading) for a pointer-based version of the same allocator and an explanation of grouping allocations by lifetime.

**An aligned test buffer in C99.** The tests below predict exact offsets, so the test buffer must start on an 8-byte boundary. If `bytes` starts at address `0x20`, the first allocation uses three bytes and leaves the cursor at `0x23`. The next 8-byte boundary is `0x28`: skip five bytes and return `bytes + 8`. A plain `unsigned char` array may start at any address, say `0x21`; then the same boundary would be `bytes + 7`, and `bytes + 8` would be the wrong expectation.

C99 has no keyword that says "start this array on an 8-byte boundary". C11 added `_Alignas` ([C11 §6.7.5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf)), and C++ has `alignas`, but neither is C99: under `-std=c99 -pedantic`, clang warns `'_Alignas' is a C11 extension`. The C99 tool is a union. A pointer to a union, suitably converted, points to each of its members ([C99 §6.7.2.1 ¶14](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), so every member starts at the union's own address, and the compiler must place the union where its strictest member may live. Pair the 16 bytes with a `uint64_t`, and `bytes` starts on an 8-byte boundary on the 64-bit targets this engine builds for: x64 Windows and x86-64 or arm64 macOS and Linux.

Add the union near the top of `arena_test.c`, after the includes. It's a test fixture, not library code, so it stays in this file:

```c file:memorymigration/memory_test/arena_test.c
#include "utest.h"
#include "arena.h"
#include <stdint.h>

/* C99 has no alignas. A union starts at an address that suits every member,
   so bytes starts wherever a uint64_t may: an 8-byte boundary on x64 and arm64. */
typedef union {
    unsigned char bytes[16];
    uint64_t align8;
} AlignedBytes16;

// ... existing Arena tests ...
```

The tests never read or write `align8`; it exists only for its alignment. Lesson 03 retires this union: the shared test arena hands out slices aligned by the very `arena_alloc` you're about to write.

Append the tests to `arena_test.c`. The two `8`s serve different purposes: `uint64_t` controls where the **test buffer** starts, while the last argument to `arena_alloc(&arena, 8, 8)` controls where the **returned slice** starts. The allocator computes padding from the actual address and does not assume the caller aligned the buffer.

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.RejectsZeroAlignment test ...

UTEST(Arena, PadsTheNextSlice)
{
    AlignedBytes16 storage;
    Arena arena;
    arena_init(&arena, storage.bytes, sizeof(storage.bytes));
    ASSERT_EQ((void *)storage.bytes, arena_alloc(&arena, 3, 1));
    EXPECT_EQ((void *)(storage.bytes + 8), arena_alloc(&arena, 8, 8));
    EXPECT_EQ(sizeof(storage.bytes), arena.used);
}

UTEST(Arena, RejectsWhenOnlyPaddingMakesItTooLarge)
{
    AlignedBytes16 storage;
    Arena arena;
    /* Advertise 15 of the 16 real bytes: 3 used + 5 padding + 8 payload is one too many. */
    arena_init(&arena, storage.bytes, 15);
    ASSERT_TRUE(arena_alloc(&arena, 3, 1) != NULL);
    EXPECT_TRUE(arena_alloc(&arena, 8, 8) == NULL);
    EXPECT_EQ(3u, arena.used);
}
```

> [!failure] Red
> Run `build.exe` and the filtered tests. Two tests fail. In `PadsTheNextSlice`, the allocator returns byte three: clang shows the two addresses differing in their last hex digit (`…8 vs …3`), then `Actual : 16 vs 11`. `RejectsWhenOnlyPaddingMakesItTooLarge` also fails, because the allocator checks only the payload size: the 8-byte request fits in the 12 bytes after `used = 3`, so it returns a pointer and `used` becomes `11`. The filtered run ends with `[  FAILED  ] 2 tests, listed below:` and exits with status `2`.

**Compute padding from the actual address.** With three bytes used, a base at `32` (`0x20`) puts the cursor at `35` (`0x23`). Dividing by `8` leaves remainder `3`, so skip `8 - 3 = 5` bytes to reach `40` (`0x28`). A base at `33` (`0x21`) with the same three bytes used puts the cursor at `36` (`0x24`), so skip only `8 - 4 = 4` bytes. Using only `used` would incorrectly skip five bytes in both cases. If the cursor remainder is zero, skip nothing. This target provides `uintptr_t` for converting a pointer to an integer and back ([C99 §7.18.1.4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)); the code uses the integer to compute padding and keeps the pointer for byte arithmetic.

![Absolute address byte grids. With three bytes used, a base at 0x20 needs five padding bytes; a base at 0x21 needs four. Both reach the next aligned address, 0x28.](diagrams/arena-alignment-address.svg)

> [!success] Green
> In `memorymigration/memory/arena.c`, check that `#include <stdint.h>` follows `#include "arena.h"`, then replace `arena_alloc` with the version below and rerun: expect `[  PASSED  ] 5 tests.` Both fixtures leave at least five bytes after the cursor, so this version assumes the padding fits; §5.1 breaks that assumption.

```c file:memorymigration/memory/arena.c
// ... keep the includes and arena_init; replace arena_alloc below ...

void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    if (alignment == 0) {
        return NULL;
    }

    const size_t bytes_remaining = arena->capacity - arena->used;
    /* Keep the cursor as unsigned char *, the same type as Arena.base. */
    unsigned char *cursor = arena->base + arena->used;
    const uintptr_t cursor_address = (uintptr_t)cursor;
    const size_t remainder = cursor_address % alignment;
    size_t padding = 0;
    if (remainder != 0) {
        padding = alignment - remainder;
    }

    /* Temporary: assumes padding <= bytes_remaining (see §5.1). */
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

If the last fit check fails, trace the request as `3 used + 5 padding + 8 payload`, which fits 16 bytes but not 15.

**Common build failures.** `uintptr_t` comes from `<stdint.h>`. MSVC's headers happen to define it too, so a missing include can go unnoticed on Windows and then fail elsewhere; clang reports `error: unknown type name 'uintptr_t'`. If you declared `signed char *aligned_start`, clang warns `-Wpointer-sign` when you initialize it from the `unsigned char *` cursor, and MSVC warns C4057 at `/W4`. Use `unsigned char *` for both pointers: it matches `Arena.base` and is the type C uses for raw bytes.

## 5. Reject requests the arena can't honor

Each rule below gets its own failing test before its guard. Every fixture keeps the unchecked branch inside real storage, and no test dereferences the pointer it gets back, so each red is a plain assertion failure. If your `arena.c` already has a guard from an earlier attempt, comment it out to watch its test fail, then restore it.

### 5.1 Padding alone crosses the end

Append to `arena_test.c`. The union has 16 real bytes, but the arena advertises only five:

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.RejectsWhenOnlyPaddingMakesItTooLarge test ...

UTEST(Arena, RejectsWhenPaddingAloneCrossesTheEnd)
{
    AlignedBytes16 storage;
    Arena arena;
    /* Advertise 5 of the 16 real bytes so the unchecked pointer stays inside the array. */
    arena_init(&arena, storage.bytes, 5);
    ASSERT_TRUE(arena_alloc(&arena, 3, 1) != NULL);
    EXPECT_TRUE(arena_alloc(&arena, 1, 8) == NULL);
    EXPECT_EQ(3u, arena.used);
}
```

> [!failure] Red
> The arena has `5 - 3 = 2` bytes left, but the cursor needs `5` bytes of padding. `2 - 5` wraps to a huge `size_t`, the one-byte request "fits", and the allocator returns `storage.bytes + 8` with `used == 9` (clang: `Actual : 3 vs 9`).

> [!success] Green
> Replace the temporary comment and subtraction with a check that runs first. Rerun: expect `[  PASSED  ] 6 tests.` If it still fails, check the order: the comparison has to come before the subtraction, or the wrapped value has already been computed.

```c file:memorymigration/memory/arena.c
void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    // ... keep the zero-alignment guard and the padding calculation ...

    /* Subtract padding only after proving that it fits. */
    if (padding > bytes_remaining) {
        return NULL;
    }
    const size_t bytes_after_padding = bytes_remaining - padding;

    // ... keep the size check, cursor update, and return ...
}
```

### 5.2 A zero-byte request

A zero-byte slice would return the same address as the next allocation, so two callers could believe they own different objects at one address. Append:

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.RejectsWhenPaddingAloneCrossesTheEnd test ...

UTEST(Arena, RejectsZeroSize)
{
    unsigned char bytes[8];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    EXPECT_TRUE(arena_alloc(&arena, 0, 1) == NULL);
    EXPECT_EQ(0u, arena.used);
}
```

> [!failure] Red
> The allocator returns `bytes`. `used` stays `0`, so only the pointer assertion fails: one `Failure` line, `Expected : true` / `Actual : false`.

> [!success] Green
> Add this guard at the top of `arena_alloc`, above the zero-alignment guard. Rerun: expect `[  PASSED  ] 7 tests.`

```c file:memorymigration/memory/arena.c
void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    if (size == 0) {
        return NULL;
    }
    // ... keep the zero-alignment guard and the rest of the body ...
}
```

### 5.3 An alignment that isn't a power of two

This arena serves C objects, and [C11 §6.2.8 ¶4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf) requires valid object alignment values to be powers of two. Our API accepts positive powers of two as byte-boundary requests; that doesn't mean the compiler supports every one as a type's alignment. The padding formula itself works for any positive divisor: `6` is rejected by the API contract, not by the math. Append:

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.RejectsZeroSize test ...

UTEST(Arena, RejectsAlignmentThatIsNotAPowerOfTwo)
{
    AlignedBytes16 storage;
    Arena arena;
    arena_init(&arena, storage.bytes, sizeof(storage.bytes));
    EXPECT_TRUE(arena_alloc(&arena, 1, 6) == NULL);
    EXPECT_EQ(0u, arena.used);
}
```

> [!failure] Red
> The padding formula accepts `6`: the allocator returns a non-null pointer, and `used` is at least `1`. How many padding bytes it adds depends on where the stack put `storage`, so the exact `used` varies between runs and machines.

A nonzero power of two has exactly one set bit. Subtracting one clears that bit and sets the lower bits. So `8` gives `1000 & 0111 = 0000` (accept), while `6` gives `0110 & 0101 = 0100` (reject). Zero would also give an AND result of zero, which is why §3's guard must stay above this test. Compare the result to zero before storing it in `is_power_of_two`, so the Boolean is `true` exactly when its name says it should be.

![Bitwise AND compares the binary digits in each column. Eight and seven share no set bits, so eight passes. Six and five share the four's bit, so six fails.](diagrams/arena-alignment-bits.svg)

> [!success] Green
> Add `#include <stdbool.h>` after `#include <stdint.h>`, then insert the bit test after the zero-alignment guard. `bool` and `<stdbool.h>` are available in C99; only the cited object-alignment rule is from C11. Rerun: expect `[  PASSED  ] 8 tests.`

```c file:memorymigration/memory/arena.c
void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    // ... keep the zero-size and zero-alignment guards ...

    /* Parenthesize the AND: == binds tighter than &. */
    const bool is_power_of_two = (alignment & (alignment - 1)) == 0;
    if (!is_power_of_two) {
        return NULL;
    }

    // ... keep bytes_remaining, the padding calculation, both fit checks, and the cursor update ...
}
```

If most of the suite turns red at once, look at the parentheses. `alignment & (alignment - 1) == 0` parses as `alignment & ((alignment - 1) == 0)`, which is `0` for every alignment above one, so the allocator rejects nearly everything. Clang warns `& has lower precedence than ==` (`-Wparentheses`).

The full run now ends like this (clang; MSVC prints the same lines with different timings):

```text
[==========] Running 8 test cases.
...
[ RUN      ] Arena.RejectsAlignmentThatIsNotAPowerOfTwo
[       OK ] Arena.RejectsAlignmentThatIsNotAPowerOfTwo (…ns)
[==========] 8 test cases ran.
[  PASSED  ] 8 tests.
```

`build.exe` with no filter also runs the `Platform.*` tests from Lesson 01 and exits with status `0` when everything passes.

## Predict, then verify

Make a temporary copy of `Arena.PadsTheNextSlice`. Start the arena one byte into the same union, with one byte less capacity:

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena tests ...

UTEST(Arena, PredictOffsetBase)
{
    AlignedBytes16 storage;
    Arena arena;
    /* The arena's base is now one byte past an 8-byte boundary. */
    arena_init(&arena, storage.bytes + 1, 15);
    ASSERT_EQ((void *)(storage.bytes + 1), arena_alloc(&arena, 3, 1));
    /* Predict: which pointer does an 8-byte, 8-aligned request return, and what is used? */
}
```

Before you add the last two checks, predict the second pointer and `used`. Then add `EXPECT_EQ` lines for your predictions and run.

The cursor sits at `storage.bytes + 4`, so the eight-byte request still returns `storage.bytes + 8`, but it takes only four padding bytes: `3 + 4 + 8 = 15`, which is exactly the advertised capacity. The same request from the same `used` produced different padding because the base moved. That's why `arena_alloc` computes padding from the address, not from `used`. Delete the temporary test.

## What you proved

- `arena_alloc` returns aligned slices of caller-owned bytes and advances one cursor. Each rejection rule (no room, zero alignment, padding alone too large, zero size, non-power-of-two alignment) has a test that failed before its guard existed.
- A rejected request leaves `used` unchanged, so a caller can try a smaller request or report the failure without repairing the arena.
- The tests are C99 and use stack storage. The union trick gives an 8-byte-aligned buffer without C11's `_Alignas`.

What you haven't proved: nothing here allocates from pages, resets an arena, or uses typed allocations. The caller still owns the backing bytes; don't keep a slice after its backing block is released or reset. When you allocate a type, pass its alignment. C11 has `_Alignof(Type)`; the C99 equivalent measures where the compiler places the type after a `char`:

```c
typedef struct {
    char c;
    uint64_t value;
} AlignProbeU64;

/* offsetof comes from <stddef.h>; the padding before value equals uint64_t's alignment. */
uint64_t *slot = arena_alloc(&arena, sizeof(*slot), offsetof(AlignProbeU64, value));
```

**Next:** [03 · Lifetimes and the shared test arena](03-lifetimes-tutorial.md) gives this arena real backing: one `reserve_pages` reservation split into a lifetime arena and a frame arena that resets every frame, and then the shared test arena that replaces the stack arrays in every later test.

Later lessons reuse this exact `arena.h`. [Lesson 13](13-c-codegen-tutorial.md) (§3.2) passes the parser a caller-owned arena. In [Lesson 14](14-dll-migration-tutorial.md), the DLL snapshot uses the same `base`, `capacity`, and `used` descriptor with an aligned, empty buffer owned by the host. The size query counts every row, alignment gap, and copied name. The fill works with a local cursor and publishes `used` only on success; on `false`, its separate `Error *` output explains the failure without borrowing any memory from the DLL.

## References and further reading

- Chris Wellons, [Arena allocator tips and tricks](https://nullprogram.com/blog/2023/09/27/) — compare the alignment, fit check, and cursor update. Wellons advances a `beg` pointer; this lesson keeps `base` fixed and advances the `used` offset.
- Ryan Fleury, [Untangling Lifetimes: The Arena Allocator](https://www.rfleury.com/p/untangling-lifetimes-the-arena-allocator) — explains why grouping allocations by lifetime lets you reclaim them together instead of freeing each slice individually. Lesson 03 applies it.
- WG14, [C99 committee draft with technical corrigenda (N1256)](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) — §6.7.2.1 ¶14 for why a union's members share its address, §7.18.1.4 for `uintptr_t`.
- Neil Henning, [`utest.h`](https://github.com/sheredom/utest.h) — the README lists every assertion macro and the command-line options, including `--filter` and `--list-tests`.
