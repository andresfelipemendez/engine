# 03 · Lifetimes: one reservation, a lifetime arena, a frame arena, and the shared test arena

> [!info] What you'll accomplish
> ⏳ **Group** allocations by when they die instead of by what they are, and name the three lifetimes this engine needs.
>
> ✂️ **Split** one arena into two with `arena_split`, and empty an arena in one step with `arena_reset`.
>
> 🔁 **Run** three simulated frames: a lifetime arena keeps its value while a frame arena hands out the same bytes every frame, and a pointer kept across a reset reads the next frame's data.
>
> 🧪 **Build** the shared test arena: one reservation for the whole test program, reset and poisoned with `0xCD` at the top of every test.

**Prerequisites.** Finish [01 · Platform layer](01-platform-layer-tutorial.md) (`reserve_pages`, `commit_pages`, `release_pages`, `page_size`) and [02 · Arena](02-arena-tutorial.md) (`arena_init`, `arena_alloc`). `build.exe` (Windows) or `./build` (POSIX) passes every test. Run every command from the repository root: on Windows in the x64 Native Tools Command Prompt, on POSIX in any terminal with `cc`.

## Where this fits

Lesson 01 gave you pages: one OS call reserves address space, another makes part of it usable. Lesson 02 gave you an arena that hands out aligned slices of bytes it doesn't own. Nothing yet connects them, and nothing ever gives memory back except releasing the whole reservation.

This lesson answers *when* memory gets reused. The answer shapes the rest of the roadmap:

- The host in [Lesson 14](14-dll-migration-tutorial.md) and [Lesson 18](18-reload-pipeline-tutorial.md) keeps a snapshot of V1's layout and state bytes in an arena that lives exactly as long as one reload.
- Every test from [Lesson 05](05-memory-init-tutorial.md) on takes its memory from one shared test arena, reset at the top of each test. You asked for this: one allocation at program start instead of hundreds of small ones.

Both are the same pattern. You'll build it once with plain arenas, watch it work across three simulated frames, and then apply it to the test program.

## 1. Group allocations by when they die

`malloc` and `free` ask you to track the lifetime of every object separately. Most objects don't need that. Ryan Fleury's [Untangling Lifetimes: The Arena Allocator](https://www.rfleury.com/p/untangling-lifetimes-the-arena-allocator) makes the case: "a large number of allocations can be bucketed into the same arena", and once they are, "the requirement to deallocate any allocation disappears." You free the bucket, not the objects. Read his sections **Untangling Lifetimes, With Arenas** and **Frame Arenas**; the second describes an arena that "at the beginning of each frame, it has its allocation counter reset to 0", which is exactly what you'll build in §3.

So the question for each allocation isn't "what type is it?" but "when does it die?" This engine has three answers:

| Lifetime | Dies when | Examples | Arena |
| --- | --- | --- | --- |
| Process (lifetime) | The program exits | Host tables, loaded-module info, the engine's state block | Lifetime arena, never reset |
| Reload | One reload finishes, successfully or not | V1's layout snapshot and copied state bytes ([Lesson 14](14-dll-migration-tutorial.md), [Lesson 18](18-reload-pipeline-tutorial.md)) | Snapshot arena, reset before each reload |
| Frame | The next frame starts | Formatted debug text, temporary lists, parser scratch | Frame arena, reset at the top of every frame |

All three can live in **one** reservation. The host calls `reserve_pages` once, commits what it needs, and carves the committed range into arenas. That's one OS call at startup, no per-object frees, and no fragmentation between lifetimes: a frame arena can't leave holes in the lifetime arena, because they never share bytes.

The carving needs one new operation: take a range out of a parent arena and treat it as a child arena. Emptying an arena needs another. That's the whole API for this lesson.

## 2. Split one arena into two

`arena_split` carves `bytes` out of `parent` and turns them into `child`. To the parent, the child is one ordinary allocation; to the child, those bytes are its whole capacity. When the bytes don't fit, it returns `false` and changes neither arena.

Open `memorymigration/memory/arena.h`. Add `#include <stdbool.h>` after `#include <stddef.h>`, then add both declarations after `arena_alloc`:

```c file:memorymigration/memory/arena.h
#ifndef ARENA_H
#define ARENA_H

#include <stddef.h>
#include <stdbool.h>

// ... existing Arena typedef ...

void arena_init(Arena *arena, void *memory, size_t capacity);
void *arena_alloc(Arena *arena, size_t size, size_t alignment);

/* Carves bytes out of parent into child. On failure, parent and child are unchanged. */
bool arena_split(Arena *parent, size_t bytes, size_t alignment, Arena *child);
/* Forgets every allocation and keeps the memory; old pointers now alias new allocations. */
void arena_reset(Arena *arena);

#endif
```

Add compiling stubs at the end of `memorymigration/memory/arena.c`:

```c file:memorymigration/memory/arena.c
// ... existing arena_init and arena_alloc ...

bool arena_split(Arena *parent, size_t bytes, size_t alignment, Arena *child)
{
    (void)parent;
    (void)bytes;
    (void)alignment;
    (void)child;
    return false;
}

void arena_reset(Arena *arena)
{
    (void)arena;
}
```

These tests go in `arena_test.c` with the other `Arena.*` tests, so `--filter=Arena.*` covers the whole arena API. They use stack arrays, like Lesson 02: the shared test arena doesn't exist until §4.

### 2.1 Carve the child from the front

Append to `memorymigration/memory_test/arena_test.c`:

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena tests from Lesson 02 ...

UTEST(Arena, SplitCarvesTheChildFromTheParent)
{
    unsigned char storage[64];
    Arena parent = {0};
    arena_init(&parent, storage, sizeof(storage));
    Arena child = {0};

    ASSERT_TRUE(arena_split(&parent, 16, 1, &child));

    EXPECT_TRUE(child.base == storage);
    EXPECT_EQ((size_t)16, child.capacity);
    EXPECT_EQ((size_t)0, child.used);
    /* The parent now counts the child's 16 bytes as used. */
    EXPECT_EQ((size_t)16, parent.used);
}
```

Run `build.exe` (or `./build`), then just this test:

```sh
out/memory_test '--filter=Arena.Split*'
```

On Windows, write `out\memory_test.exe --filter=Arena.Split*`. On POSIX, keep the quotes: zsh, the macOS default shell, treats an unquoted `*` as a file pattern and stops with `no matches found: --filter=Arena.Split*`.

> [!failure] Red
> `Arena.SplitCarvesTheChildFromTheParent` fails at the `ASSERT_TRUE` on `arena_split` (clang: `Expected : true`, `Actual : false`). The `ASSERT` returns from the test, so none of the `EXPECT` lines run, and nothing reads `child.base` while it's still `NULL`.

Fake it: the only fixture so far starts from an empty parent, so carving from `parent->base` passes.

```c file:memorymigration/memory/arena.c
bool arena_split(Arena *parent, size_t bytes, size_t alignment, Arena *child)
{
    (void)alignment;
    /* fake: always carves from the front of the parent */
    arena_init(child, parent->base, bytes);
    parent->used = bytes;
    return true;
}
```

> [!success] Green
> Rebuild and rerun the filter: `[  PASSED  ] 1 tests.`

### 2.2 Start after earlier allocations

The fake ignores anything the parent already handed out. That breaks as soon as the lifetime arena isn't the first thing carved. This test allocates 3 bytes first, then asks for an 8-aligned child. The child must start after those 3 bytes, on an 8-byte boundary, and the parent's next allocation must land after the child.

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.SplitCarvesTheChildFromTheParent ...

UTEST(Arena, SplitStartsAfterEarlierAllocations)
{
    unsigned char storage[64];
    Arena parent = {0};
    arena_init(&parent, storage, sizeof(storage));
    unsigned char *first = arena_alloc(&parent, 3, 1);
    ASSERT_TRUE(first != NULL);
    Arena child = {0};

    ASSERT_TRUE(arena_split(&parent, 16, 8, &child));

    /* The child must not overlap the 3 bytes the parent already handed out. */
    EXPECT_TRUE(child.base >= first + 3);
    EXPECT_EQ((uintptr_t)0, (uintptr_t)child.base % 8);
    /* Nor may the parent's next allocation land inside the child. */
    unsigned char *later = arena_alloc(&parent, 1, 1);
    ASSERT_TRUE(later != NULL);
    EXPECT_TRUE(later >= child.base + child.capacity);
}
```

The checks don't depend on where `storage` happens to start: the test compares addresses with each other and with the alignment, not with a fixed offset. `uintptr_t` comes from `<stdint.h>`, which `arena_test.c` already includes since Lesson 02.

> [!failure] Red
> `Arena.SplitStartsAfterEarlierAllocations` fails at `EXPECT_TRUE(child.base >= first + 3)`: the fake handed out `storage` again, on top of the 3 bytes `first` owns. The other `EXPECT`s may also fail, depending on where `storage` sits in memory.

The parent already knows how to find the next aligned free byte and how to check the fit: that's `arena_alloc`. Use it, still without handling failure:

```c file:memorymigration/memory/arena.c
bool arena_split(Arena *parent, size_t bytes, size_t alignment, Arena *child)
{
    /* The child's bytes are an ordinary allocation from the parent. */
    arena_init(child, arena_alloc(parent, bytes, alignment), bytes);
    return true;
}
```

> [!success] Green
> Rebuild and rerun `'--filter=Arena.Split*'`: `[  PASSED  ] 2 tests.`

### 2.3 Fail without moving anything

When the parent is too full, `arena_alloc` returns `NULL` and leaves `used` alone (Lesson 02). The current `arena_split` ignores that and builds a child with a `NULL` base and a nonzero capacity: an arena that will crash the first caller that trusts it.

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.SplitStartsAfterEarlierAllocations ...

UTEST(Arena, SplitThatDoesNotFitLeavesBothArenasUnchanged)
{
    unsigned char storage[64];
    Arena parent = {0};
    arena_init(&parent, storage, sizeof(storage));
    ASSERT_TRUE(arena_alloc(&parent, 40, 1) != NULL);
    Arena child = {0};

    /* 64 - 40 = 24 bytes remain; ask for 32. */
    EXPECT_FALSE(arena_split(&parent, 32, 1, &child));

    EXPECT_EQ((size_t)40, parent.used);
    EXPECT_TRUE(child.base == NULL);
    EXPECT_EQ((size_t)0, child.capacity);
}
```

The test never writes through `child.base`, so the red is safe even though the broken child has a `NULL` base.

> [!failure] Red
> `EXPECT_FALSE(arena_split(...))` fails (clang: `Expected : false`, `Actual : true`), and so does the capacity check (`Actual : 0 vs 32`). `parent.used` stays `40`: `arena_alloc` already refused to move it.

Check the allocation before building the child:

```c file:memorymigration/memory/arena.c
bool arena_split(Arena *parent, size_t bytes, size_t alignment, Arena *child)
{
    /* Alignment and the fit check come from arena_alloc, which leaves parent alone on failure. */
    void *memory = arena_alloc(parent, bytes, alignment);
    if (memory == NULL) {
        return false;
    }
    arena_init(child, memory, bytes);
    return true;
}
```

> [!success] Green
> `[  PASSED  ] 3 tests.` for the split filter. Run plain `build.exe` too: every earlier test still passes.

`child` is written only after the allocation succeeds, so a failed split leaves the caller's `child` exactly as it was. That's what the `child.base == NULL` check pins down.

### 2.4 Reset an arena

`arena_reset` is the frame arena's whole job: forget every allocation, keep the bytes. It doesn't zero anything. Clearing memory you're about to overwrite would cost time proportional to what was used, every frame.

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena.SplitThatDoesNotFitLeavesBothArenasUnchanged ...

UTEST(Arena, ResetReturnsTheBaseAgain)
{
    unsigned char storage[64];
    Arena arena = {0};
    arena_init(&arena, storage, sizeof(storage));
    unsigned char *first = arena_alloc(&arena, 16, 1);
    ASSERT_TRUE(first != NULL);
    ASSERT_TRUE(arena_alloc(&arena, 8, 1) != NULL);

    arena_reset(&arena);

    EXPECT_EQ((size_t)0, arena.used);
    EXPECT_TRUE(arena_alloc(&arena, 16, 1) == first);
}
```

> [!failure] Red
> With the stub, `used` is still `16 + 8 = 24` (clang: `Actual : 0 vs 24`), and the next 16-byte allocation returns `storage + 24`, not `first`.

```c file:memorymigration/memory/arena.c
// ... existing arena_split ...

void arena_reset(Arena *arena)
{
    arena->used = 0;
}
```

> [!success] Green
> `out/memory_test '--filter=Arena.*'` passes every `Arena` test, the Lesson 02 ones included.

**Common failure.** `unknown type name 'bool'` in `arena.h`: the `#include <stdbool.h>` line is missing. `bool` is C99, but only through that header.

## 3. Run three frames

Now use both functions the way the engine will. One reservation, two arenas: `lifetime` for values that must survive the whole run, `frame` for scratch that dies every frame.

### 3.1 Add `lifetimes_test.c` to the build

Open `build.c`. In **both** branches of `COMPILE_TESTS`, add `lifetimes_test.c` directly before the platform source line (`msvc.c` or `posix.c`), which stays last:

```c file:build.c
#ifdef _WIN32
// ... existing COMPILE_TESTS lines through memorymigration\\memory\\arena.c ...
    " memorymigration\\memory_test\\lifetimes_test.c"                     \
// ... existing msvc.c line ...
#else
// ... existing COMPILE_TESTS lines through memorymigration/memory/arena.c ...
    " memorymigration/memory_test/lifetimes_test.c"                       \
// ... existing posix.c line ...
#endif
```

Each new line starts with a space and ends with `\`, like its neighbours (Lesson 02 explains why).

### 3.2 The frame loop

Create `memorymigration/memory_test/lifetimes_test.c`. This test plays engine: reserve once, commit once, carve two arenas, run three frames.

```c file:memorymigration/memory_test/lifetimes_test.c
#include "utest.h"
#include "arena.h"
#include "platform.h"
#include <string.h>

UTEST(Lifetimes, FrameArenaReusesTheSameBytesEveryFrame)
{
    /* One reservation, one commit: the only OS calls in this test. */
    Error err = {0};
    PlatformPages pages = {0};
    ASSERT_TRUE_MSG(reserve_pages(1u << 20, &pages, &err), err.message);
    ASSERT_TRUE_MSG(commit_pages(&pages, 64u << 10, &err), err.message);

    Arena root = {0};
    arena_init(&root, pages.base, pages.committed);
    Arena lifetime = {0};
    Arena frame = {0};
    ASSERT_TRUE(arena_split(&root, 16u << 10, 16, &lifetime));
    ASSERT_TRUE(arena_split(&root, 16u << 10, 16, &frame));

    /* Allocated once, before the loop: it must outlive every frame. */
    int *frames_run = arena_alloc(&lifetime, sizeof(*frames_run), 16);
    ASSERT_TRUE(frames_run != NULL);
    *frames_run = 0;

    char *first_scratch = NULL;
    for (int frame_index = 0; frame_index < 3; frame_index += 1) {
        /* Everything the previous frame allocated dies here. */
        arena_reset(&frame);
        char *scratch = arena_alloc(&frame, 64, 1);
        ASSERT_TRUE(scratch != NULL);
        if (frame_index == 0) {
            first_scratch = scratch;
        }
        EXPECT_TRUE(scratch == first_scratch);
        snprintf(scratch, 64, "frame %d", frame_index);
        *frames_run += 1;
    }

    EXPECT_EQ(3, *frames_run);
    EXPECT_EQ((size_t)64, frame.used);
    release_pages(&pages);
}
```

The numbers: reserve 1 MB (`1u << 20`) of address space, commit the first 64 KB (`64u << 10`), and carve 16 KB (`16u << 10`) each for `lifetime` and `frame`. The remaining 32 KB of committed bytes stay in `root` for later carving. Alignment `16` is generous for an `int`; Lesson 02's alignment probe gives the exact value if you need it.

If `platform.h` isn't found, include it the same way your `platform_test.c` does from Lesson 01. `snprintf` needs `<stdio.h>`, which `utest.h` already includes.

Run `build.exe`, then `out/memory_test '--filter=Lifetimes.*'`.

> [!success] Green
> `[  PASSED  ] 1 tests.` Every frame got the same 64 bytes back, `frame.used` is `64` after three frames rather than `192`, and the counter in `lifetime` reached `3`.

The test passed on its first run because §2 already built both functions. Make sure it can fail: delete the `arena_reset(&frame);` line and rerun. Frames 1 and 2 get `first_scratch + 64` and `first_scratch + 128`, so `EXPECT_TRUE(scratch == first_scratch)` fails twice and `frame.used` reads `192` (clang: `Actual : 64 vs 192`). Put the line back.

That `192` is the leak you'd get without a frame arena: memory that grows every frame until the arena is full. With the reset, the frame's cost is bounded by its biggest frame, not by how long the game runs.

### 3.3 The classic bug: a pointer that outlives its frame

Before you run the next test, predict what `kept` reads.

```c file:memorymigration/memory_test/lifetimes_test.c
// ... existing Lifetimes.FrameArenaReusesTheSameBytesEveryFrame ...

UTEST(Lifetimes, FramePointerSeesTheNextFramesData)
{
    unsigned char storage[64];
    Arena frame = {0};
    arena_init(&frame, storage, sizeof(storage));

    /* Frame 1: a name lives in scratch, and someone keeps a pointer to it. */
    char *name = arena_alloc(&frame, 8, 1);
    ASSERT_TRUE(name != NULL);
    memcpy(name, "player", sizeof("player"));
    const char *kept = name;

    /* Frame 2: the same bytes are handed out again. */
    arena_reset(&frame);
    char *other = arena_alloc(&frame, 8, 1);
    ASSERT_TRUE(other != NULL);
    memcpy(other, "enemy", sizeof("enemy"));

    /* The bug: kept still "works", but it reads frame 2's data. */
    EXPECT_STREQ("enemy", kept);
}
```

> [!success] Green
> It passes: `kept` reads `"enemy"`. Nothing crashed, nothing warned, and the value is wrong.

This test documents the bug rather than preventing it, so it's worth being precise about why reading `kept` is legal C and still a bug.

In C, a pointer becomes indeterminate when the **object** it points to reaches the end of its lifetime, and using it after that is undefined behavior ([C99 §6.2.4 ¶2](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). After `free(p)`, that's exactly what has happened. `arena_reset` ends no object's lifetime: it changes one `size_t`. The bytes `kept` points into are still elements of `storage`, which is in scope; in the engine they're still committed pages owned by the reservation. Reading them is reading an array, and you get whatever bytes are there now.

So the bug is logical, not a memory-safety violation. That makes it worse in one way: AddressSanitizer reports use-after-free because `free` tells it the object died, but `arena_reset` tells it nothing. No sanitizer sees this mistake. The defence is the ownership rule itself: **a pointer into the frame arena must not be stored anywhere that outlives the frame.** The shared test arena in §4 adds a second defence, poison, so a test that breaks the rule at least reads a recognizable value.

### 3.4 The fix: copy into the arena that lives long enough

If a value must outlive the frame, copy it into an arena that does:

```c file:memorymigration/memory_test/lifetimes_test.c
// ... existing Lifetimes.FramePointerSeesTheNextFramesData ...

UTEST(Lifetimes, CopyIntoTheLifetimeArenaSurvivesReset)
{
    unsigned char storage[64];
    Arena root = {0};
    arena_init(&root, storage, sizeof(storage));
    Arena lifetime = {0};
    Arena frame = {0};
    ASSERT_TRUE(arena_split(&root, 16, 1, &lifetime));
    ASSERT_TRUE(arena_split(&root, 16, 1, &frame));

    char *name = arena_alloc(&frame, 8, 1);
    ASSERT_TRUE(name != NULL);
    memcpy(name, "player", sizeof("player"));
    /* The fix: anything that must outlive the frame is copied into the arena that outlives it. */
    char *kept = arena_alloc(&lifetime, 8, 1);
    ASSERT_TRUE(kept != NULL);
    memcpy(kept, name, sizeof("player"));

    arena_reset(&frame);
    char *other = arena_alloc(&frame, 8, 1);
    ASSERT_TRUE(other != NULL);
    memcpy(other, "enemy", sizeof("enemy"));

    EXPECT_STREQ("player", kept);
}
```

> [!success] Green
> `out/memory_test '--filter=Lifetimes.*'` prints `[  PASSED  ] 3 tests.`

Check that this test can fail: replace the three `kept` lines (`arena_alloc(&lifetime, ...)`, its `ASSERT`, and the `memcpy`) with `char *kept = name;`. The test now fails with `Expected : "player"`, `Actual : "enemy"`. Undo the change.

This is the same move the host makes in [Lesson 14](14-dll-migration-tutorial.md): the DLL's layout tables live as long as the DLL, so the host copies them into its own arena before unloading V1.

## 4. The shared test arena

Look at a test from the test program's point of view. A test is a frame: it allocates, checks, and is done. Nothing it allocated should survive into the next test. So the test program needs exactly what §3 built:

- **One reservation** for the whole run, made in `main` before any test, instead of a stack array or a fresh allocation in every test.
- **A reset at the top of each test**, so every test starts from an empty arena.

One addition makes it better than a plain frame arena: **poison**. `arena_reset` leaves the old bytes in place, so a test that forgets to initialize something would read whatever the previous test left there. That makes the failure depend on which tests ran before it: it passes alone under `--filter` and fails in the full run, or the other way round. Instead, `test_arena_reset` fills the bytes the last test used with `0xCD` before emptying the arena. An uninitialized read then sees `0xCD` every time, in every order.

`0xCD` isn't arbitrary. Microsoft's debug CRT fills newly allocated heap blocks with the same value: "New objects are filled with 0xCD when they're allocated" ([CRT debug heap details](https://learn.microsoft.com/en-us/cpp/c-runtime-library/crt-debug-heap-details#find-buffer-overruns-with-debug-heap)). If you've debugged MSVC code, `0xCDCDCDCD` in a watch window already means "nobody wrote this".

### 4.1 Declare the API and add the files to the build

The test arena is test infrastructure, not engine code, so it lives in `memorymigration/memory_test/`. Create the header:

```c file:memorymigration/memory_test/test_arena.h
#ifndef TEST_ARENA_H
#define TEST_ARENA_H

#include <stdbool.h>
#include <stddef.h>
#include "arena.h"
#include "error.h"

/* Call once, from main, before any test runs. */
bool test_arena_init(size_t reserve_bytes, size_t commit_bytes, Error *err);
/* Poisons what the previous test used with 0xCD, empties the arena, and returns it. */
Arena *test_arena_reset(void);

#endif
```

Create `memorymigration/memory_test/test_arena.c` with stubs. The `init` stub fails on purpose, with a message, so you can see the failure path in `main` work before anything else:

```c file:memorymigration/memory_test/test_arena.c
#include "test_arena.h"
#include "platform.h"
#include <stdio.h>

bool test_arena_init(size_t reserve_bytes, size_t commit_bytes, Error *err)
{
    (void)reserve_bytes;
    (void)commit_bytes;
    SET_ERROR(err, "test_arena_init: not implemented");
    return false;
}

Arena *test_arena_reset(void)
{
    return NULL;
}
```

`<stdio.h>` is there because `SET_ERROR` expands to `snprintf`.

Create `memorymigration/memory_test/test_arena_test.c` with only the include for now. Its tests come in §4.4.

```c file:memorymigration/memory_test/test_arena_test.c
#include "utest.h"
```

Add both files to `build.c`, after `lifetimes_test.c` and before the platform source line, in **both** branches:

```c file:build.c
#ifdef _WIN32
// ... existing COMPILE_TESTS lines through lifetimes_test.c ...
    " memorymigration\\memory_test\\test_arena.c"                         \
    " memorymigration\\memory_test\\test_arena_test.c"                    \
// ... existing msvc.c line ...
#else
// ... existing COMPILE_TESTS lines through lifetimes_test.c ...
    " memorymigration/memory_test/test_arena.c"                           \
    " memorymigration/memory_test/test_arena_test.c"                      \
// ... existing posix.c line ...
#endif
```

### 4.2 Replace `UTEST_MAIN()` with your own `main`

`UTEST_MAIN()` expands to two things: `UTEST_STATE();`, which defines utest's global test list, and a `main` that only calls `utest_main`. You need a step between them, so write them out. Replace the whole file:

```c file:memorymigration/memory_test/test_main.c
#include <stdio.h>
#include "utest.h"
#include "test_arena.h"

/* Defines utest's global state; main() is ours so the shared arena exists before any test runs. */
UTEST_STATE();

/* Same signature UTEST_MAIN() expands to: utest_main takes const char *const argv[]. */
int main(int argc, const char *const argv[])
{
    Error err = {0};
    /* 1 GB of address space, 64 MB of it usable. */
    if (!test_arena_init(1ull << 30, 64u << 20, &err)) {
        printf("test_arena_init failed: %s\n", err.message);
        return 1;
    }
    return utest_main(argc, argv);
}
```

Why these sizes: reserving 1 GB costs address space only, which a 64-bit process has plenty of. Committing 64 MB counts against the machine's commit limit (Lesson 01), so commit what the suite needs, not the reservation. If a later test outgrows 64 MB, raise the commit number; nothing else changes. `unsigned long long` and the `ull` suffix are C99.

The semicolon after `UTEST_STATE()` is required: under MSVC the macro ends with a declaration that needs it.

> [!failure] Red
> Run `build.exe`. The test program prints one line and runs no tests:
>
> ```text
> test_arena_init failed: test_arena_init: not implemented
> ```
>
> `build` exits with status `1`. Every earlier test is skipped, which is the point: a test program whose shared memory failed to set up must not report green.

### 4.3 Make `test_arena_init` reserve, commit, and keep one arena

Replace the whole of `test_arena.c`:

```c file:memorymigration/memory_test/test_arena.c
#include "test_arena.h"
#include "platform.h"

/* Never released: the OS reclaims the reservation when the test program exits. */
static Arena shared_arena;

bool test_arena_init(size_t reserve_bytes, size_t commit_bytes, Error *err)
{
    /* Local until both calls succeed, so a failed init leaves the shared arena as it was. */
    PlatformPages pages = {0};
    if (!reserve_pages(reserve_bytes, &pages, err)) {
        return false;
    }
    if (!commit_pages(&pages, commit_bytes, err)) {
        release_pages(&pages);
        return false;
    }
    arena_init(&shared_arena, pages.base, pages.committed);
    return true;
}

Arena *test_arena_reset(void)
{
    return NULL;
}
```

Notice three decisions:

- **`shared_arena` is `static` state, not a static function.** Every function here is public and tested; the variable is file-private so that only `test_arena_reset` hands it out.
- **The `PlatformPages` stays local.** The arena records the base and the committed size, and that's all the tests need. The pages are never released; process exit returns them.
- **A failed commit releases the reservation.** Without it, the error path would leak 1 GB of address space. That doesn't matter in a test program that is about to exit, but the habit matters in the host.

> [!success] Green
> `build.exe` runs every test again and passes. The arena exists; nothing uses it yet.

### 4.4 Test-drive `test_arena_reset`

These tests run inside the program that uses the shared arena, which is the point: they test the real one, not a copy.

**Return the shared arena.** Add the first test to `test_arena_test.c`:

```c file:memorymigration/memory_test/test_arena_test.c
#include "utest.h"
#include "test_arena.h"
#include "platform.h"
#include <string.h>

UTEST(TestArena, ReturnsTheSharedArena)
{
    Arena *first = test_arena_reset();
    Arena *second = test_arena_reset();

    ASSERT_TRUE(first != NULL);
    EXPECT_TRUE(first == second);
}
```

> [!failure] Red
> `out/memory_test '--filter=TestArena.*'`: `TestArena.ReturnsTheSharedArena` fails at `ASSERT_TRUE(first != NULL)`.

In `test_arena_reset`, replace `return NULL;` with `return &shared_arena;`.

> [!success] Green
> `[  PASSED  ] 1 tests.`

**Empty it.** Append:

```c file:memorymigration/memory_test/test_arena_test.c
// ... existing TestArena.ReturnsTheSharedArena ...

UTEST(TestArena, ResetEmptiesTheArena)
{
    Arena *arena = test_arena_reset();
    ASSERT_TRUE(arena_alloc(arena, 32, 1) != NULL);

    arena = test_arena_reset();

    EXPECT_EQ((size_t)0, arena->used);
}
```

> [!failure] Red
> `Expected : ((size_t)0) == (arena->used)`, `Actual : 0 vs 32`.

Reuse §2.4:

```c file:memorymigration/memory_test/test_arena.c
Arena *test_arena_reset(void)
{
    arena_reset(&shared_arena);
    return &shared_arena;
}
```

> [!success] Green
> `[  PASSED  ] 2 tests.`

**Poison what the last test used.** Append:

```c file:memorymigration/memory_test/test_arena_test.c
// ... existing TestArena.ResetEmptiesTheArena ...

UTEST(TestArena, ResetPoisonsTheBytesTheLastTestUsed)
{
    Arena *arena = test_arena_reset();
    unsigned char *bytes = arena_alloc(arena, 4, 1);
    ASSERT_TRUE(bytes != NULL);
    memset(bytes, 0x11, 4);

    test_arena_reset();

    /* Reading after reset is fine: the shared arena still owns these committed bytes. */
    EXPECT_EQ(0xCD, bytes[0]);
    EXPECT_EQ(0xCD, bytes[3]);
}
```

This test reads through a pointer kept across a reset on purpose: §3.3's bug, used as a probe. It's safe for the same reason: the bytes are still committed and owned.

> [!failure] Red
> Both checks fail with the old values: `Actual : 205 vs 17` (`0xCD` is `205`, `0x11` is `17`). Under MSVC you see only the file and line; the numbers appear under clang.

Add `#include <string.h>` after `#include "platform.h"` in `test_arena.c`, a name for the value, and the `memset`:

```c file:memorymigration/memory_test/test_arena.c
#include "test_arena.h"
#include "platform.h"
#include <string.h>

#define TEST_ARENA_POISON 0xCD

// ... existing shared_arena and test_arena_init ...

Arena *test_arena_reset(void)
{
    /* Only [0, used) can hold the last test's values. */
    memset(shared_arena.base, TEST_ARENA_POISON, shared_arena.used);
    arena_reset(&shared_arena);
    return &shared_arena;
}
```

> [!success] Green
> `[  PASSED  ] 3 tests.`

**Poison the bytes no test has touched yet.** Why only `[0, used)`? Because poisoning all 64 MB before every test would cost a 64 MB `memset` per test, hundreds of times. But that leaves a gap. Fresh pages from the OS read `0`. A test that reads uninitialized byte 150 sees `0` when it runs alone and `0xCD` when an earlier test happened to use 200 bytes: exactly the order dependence poison was meant to remove. Close the gap once, at init. Append:

```c file:memorymigration/memory_test/test_arena_test.c
// ... existing TestArena.ResetPoisonsTheBytesTheLastTestUsed ...

UTEST(TestArena, BytesNoTestTouchedArePoisonToo)
{
    Arena *arena = test_arena_reset();

    /* No test allocates anywhere near the last committed byte. */
    EXPECT_EQ(0xCD, arena->base[arena->capacity - 1]);
}
```

> [!failure] Red
> `Actual : 205 vs 0`: the last committed byte is still the OS's zero.

In `test_arena_init`, poison the whole committed range before initializing the arena:

```c file:memorymigration/memory_test/test_arena.c
bool test_arena_init(size_t reserve_bytes, size_t commit_bytes, Error *err)
{
    // ... existing reserve_pages and commit_pages checks ...
    /* Poison once up front, so bytes no test has touched yet read the same as reused ones. */
    memset(pages.base, TEST_ARENA_POISON, pages.committed);
    arena_init(&shared_arena, pages.base, pages.committed);
    return true;
}
```

> [!success] Green
> `[  PASSED  ] 4 tests.`

Now one invariant holds between tests: **every committed byte reads `0xCD`**. Init poisons everything once; each reset re-poisons what the last test was handed, including alignment padding inside `[0, used)`. So `test_arena_reset` doesn't need to touch bytes past the old `used`: they're already poison. The price is one 64 MB `memset` at startup, a few milliseconds, which also makes those 64 MB resident for the run. A test that writes past its own allocation breaks the invariant; that's a bug in the test, and the next lesson to read those bytes will see it.

**A failed init keeps the arena you have.** The local `PlatformPages` in `test_arena_init` was a design choice; pin it with a test. Committing two pages of a one-page reservation must fail (Lesson 01's `commit_pages` refuses to commit past the reservation):

```c file:memorymigration/memory_test/test_arena_test.c
// ... existing TestArena.BytesNoTestTouchedArePoisonToo ...

UTEST(TestArena, FailedInitKeepsTheSharedArena)
{
    unsigned char *base_before = test_arena_reset()->base;
    Error err = {0};

    /* Committing two pages of a one-page reservation must fail. */
    EXPECT_FALSE(test_arena_init(page_size(), 2 * page_size(), &err));
    EXPECT_NE('\0', err.message[0]);

    EXPECT_TRUE(test_arena_reset()->base == base_before);
}
```

> [!success] Green
> `[  PASSED  ] 5 tests.` for `'--filter=TestArena.*'`, and the full `build.exe` run passes.

It passed on the first run, so check that it can fail. In `test_arena_init`, move the `arena_init(&shared_arena, ...)` line up to directly after the `reserve_pages` check, a natural slip. The failed commit now leaves `shared_arena` pointing at the released reservation, and the last `EXPECT_TRUE` fails. Move the line back before running anything else: that mutation breaks the shared arena for every test after it.

**Common failures**

- `cannot open include file 'platform.h'` (MSVC) or `'platform.h' file not found` (clang) from `test_arena.c` or `lifetimes_test.c`: include `platform.h` and `error.h` the same way `platform_test.c` does from Lesson 01.
- `implicit declaration of function 'memset'`, or `memset` resolving to something odd: `<string.h>` must reach the C library's header. If the repository root is on your include path and the old root `string.h` still exists, it shadows the standard one; Lesson 01 renamed it to `engine_string.h`.
- `multiple definition of 'utest_state'` or of `main`: `UTEST_MAIN()` is still in `test_main.c`, or appears in another file. `UTEST_STATE();` and `main` must appear exactly once, in `test_main.c`.
- Every test fails right after a reset, or crashes in `memset`: `test_arena_init` wasn't called before `utest_main`, so `shared_arena.base` is `NULL`. Check `main`.

### 4.5 Why an explicit call instead of a utest fixture

utest has fixtures, so why not let the framework call `test_arena_reset`? Look at what [`utest.h`](https://github.com/sheredom/utest.h) does with one. `UTEST_F(FIXTURE, NAME)` registers the test under the name `FIXTURE.NAME`, where `FIXTURE` is a struct type, and each fixture struct gets its own `UTEST_F_SETUP(FIXTURE)` and `UTEST_F_TEARDOWN(FIXTURE)`. utest has no setup hook that runs before every test.

That leaves two options, both worse than one line:

- **One shared fixture**, say `struct TestArena`. Every test becomes `TestArena.Something`, and `--filter=Lexer.*` no longer selects the lexer tests.
- **One fixture per suite**: `struct Lexer`, `struct Memory`, and so on, each with a setup and teardown that call the same function. The suite names survive, but every suite repeats the boilerplate, and the reset happens somewhere the test body doesn't show.

`Arena *arena = test_arena_reset();` as the first line keeps the suite names, costs one line, and says in the test itself where its memory comes from. Explicit over implicit.

## 5. The convention every later lesson uses

From [Lesson 05](05-memory-init-tutorial.md) on, every test that needs memory starts the same way:

```c
UTEST(Memory, SomeBehavior)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    // ... the test ...
}
```

This is a preview: `MemoryBlock` arrives in Lesson 05. Two rules come with it:

- **Reset first, then allocate.** Never cache an `Arena *` or a slice in a `static` between tests. Each test owns the arena from its first line to its last.
- **Real storage, smaller advertised capacity** still gives you safe reds. Allocate the real size from the arena and advertise less: `{ .base = arena_alloc(arena, 16, 16), .capacity = 4 }`. If the code under test writes one byte too far, it writes into memory the test owns, not past the end of anything, and the red comes from an assertion. With poison you can even catch the stray write: before the overrun, `block.base[block.capacity]` reads `0xCD`.

### 5.1 Retire `AlignedBytes16`

Lesson 02 used the `AlignedBytes16` union to get an 8-aligned stack buffer without C11's `_Alignas`. The shared test arena gives you aligned bytes directly, so retire the union. In each `arena_test.c` test that declares `AlignedBytes16 storage;`, replace that line with:

```c file:memorymigration/memory_test/arena_test.c
    /* 16 real bytes on an 8-byte boundary, from the shared test arena. */
    unsigned char *bytes = arena_alloc(test_arena_reset(), 16, 8);
    ASSERT_TRUE(bytes != NULL);
```

Then, in those tests, change `storage.bytes` to `bytes`, and change `sizeof(storage.bytes)` to `16`. Watch that last one: `sizeof(bytes)` is the size of a pointer (`8` on 64-bit), not `16`. If you write it, `PadsTheNextSlice` advertises 8 bytes, its 8-byte request at offset 8 no longer fits, and the test fails by assertion. Finally add `#include "test_arena.h"` at the top of `arena_test.c` and delete the `AlignedBytes16` typedef.

The arena under test is a local `Arena` built on 16 bytes taken from the shared one. Arenas nest: that's §2's split, done by hand.

> [!success] Green
> `build.exe` passes. `out/memory_test '--filter=Arena.*'` still runs every Lesson 02 and Lesson 03 arena test.

The remaining stack arrays (`unsigned char storage[64]`) don't depend on alignment, so they may stay. Move them over too if you want one rule everywhere.

## What you proved

- `arena_split` carves an aligned child out of a parent after anything already allocated, and a split that doesn't fit changes neither arena. `arena_reset` makes the next allocation return the base again.
- One reservation can hold arenas with different lifetimes. Over three frames, the frame arena handed out the same 64 bytes every frame while a lifetime value kept counting.
- A pointer kept across a reset reads the next frame's data without crashing. That's a logical bug, not undefined behavior, and no sanitizer reports it; copying into a longer-lived arena fixes it.
- The test program reserves 1 GB once, commits 64 MB, and every test can start from an empty arena whose unwritten bytes read `0xCD`, regardless of test order. A failed init stops the run with a message and leaves the arena unchanged.

What you haven't proved: nothing here checks that a test *doesn't* keep a pointer across a reset; the poison only makes the mistake visible. The host's reload-lifetime snapshot arena arrives in [Lesson 14](14-dll-migration-tutorial.md), and the frame loop itself only in the host.

**Next:** [04 · Test watch](04-test-watch-tutorial.md) reruns this suite every time you save a file.

## Sources and further reading

- Ryan Fleury, [Untangling Lifetimes: The Arena Allocator](https://www.rfleury.com/p/untangling-lifetimes-the-arena-allocator): the sections **Untangling Lifetimes, With Arenas** and **Frame Arenas** are the idea behind §1 and §3; **Implementation Notes** describes reserving a large range of address space and committing pages as needed, as Lesson 01 does.
- Microsoft, [CRT debug heap details](https://learn.microsoft.com/en-us/cpp/c-runtime-library/crt-debug-heap-details#find-buffer-overruns-with-debug-heap): the fill-value table for `0xCD` (new objects), `0xDD` (freed blocks), and `0xFD` (guard bytes).
- WG14, [C99 committee draft with technical corrigenda (N1256)](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf): §6.2.4 ¶2 for object lifetime and indeterminate pointers, the rule `arena_reset` doesn't trigger.
- Neil Henning, [`utest.h`](https://github.com/sheredom/utest.h): search the header for `UTEST_F(` to see how fixture tests are named, and for `UTEST_MAIN` to see the `main` you replaced.
