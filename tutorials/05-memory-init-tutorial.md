# 05 · Test `memory_init`

> [!info] What you'll accomplish
> 🧱 **Create** `memory.h`, `memory.c`, and `memory_test.c`, and add them to the builder's file lists.
>
> 🧪 **Run** your first `memory_init` test on bytes from the shared test arena.
>
> 🛡️ **Reject** null and undersized blocks without writing a header, and prove it with the arena's poison.

**Prerequisites.** Finish Lessons [00](00-bootstrap-tutorial.md) through [04](04-test-watch-tutorial.md). You need `test_arena_reset()` from Lesson 03, and from Lesson 04 the `TEST_SOURCES` and `TEST_HEADERS` lists in `memorymigration/memory/builder.c`. Run every command from the repository root: in the **x64 Native Tools Command Prompt for VS** on Windows, or any terminal with `cc` on macOS or Linux.

**Where this fits in migration.** The host supplies writable bytes; engine-side initialization gives those bytes a structure. Here the test plays the host and checks the simplest header before there are any regions to migrate. In Lesson 08, initialization will reserve regions as well; in Lesson 14, the destination DLL initializes its own block before the host copies values into it.

> [!tip] Porting from the Google Test version
> If you finished this lesson under Google Test, your `memorymigration/memory_test/test.cpp` starts with `CheckCursors` and three tests: `MemoryInit.SetsCurors`, `MemoryInit.RejectsUndesizeBlock`, and `MemoryInit.RejectsNullBlock`. Your `memory_init` is already the Lesson 08 version, with regions. Keep it; port only the tests.
>
> 1. Do [Create the memory library and add it to the build](#Create%20the%20memory%20library%20and%20add%20it%20to%20the%20build), but skip the `memory.h` and `memory.c` snippets: your files already exist. Delete the `#ifdef __cplusplus` / `extern "C" {` block and its closing `}` block from `memory.h`. Tests are C now, so nothing compiles that header as C++.
> 2. **Cut** (don't copy) `CheckCursors` and the three `MemoryInit` tests from `test.cpp` into `memory_test.c`. Leave the rest of `test.cpp` where it is; Lessons 06 to 09 and 13 move the rest.
> 3. `TEST(MemoryInit, …)` becomes `UTEST(MemoryInit, …)`. Fix the two typos while you rename: `SetsCurors` → `SetsCursors`, `RejectsUndesizeBlock` → `RejectsUndersizedBlock`.
> 4. **Inline `CheckCursors`.** A utest assertion only works inside a `UTEST` body. The macro writes to that test's own `utest_result` parameter, so a helper function doesn't compile. Paste the helper's body into `SetsCursors` after the allocation check and delete the helper. While you're there, fix its second `ASSERT_EQ(sizeof(Marker), engine->size);`: it checks `Engine` twice and never checks `Editor`. Make it `editor->size`, as in [Lesson 08 §3](08-memory-index-tutorial.md#3.%20Require%20the%20other%20regions%20before%20adding%20a%20loop).
> 5. **Replace `malloc`/`free`** with the arena lines from §1, and give `RejectsUndersizedBlock` the arena storage and poison check from §2. `RejectsNullBlock` needs no memory and doesn't change.
> 6. Run the bootstrap script, then `out\memory_test.exe --filter=MemoryInit.*` (POSIX: `out/memory_test '--filter=MemoryInit.*'`). Expect `[  PASSED  ] 3 tests.` Clang also prints one warning from your `memory.c`: `comparison of integers of different signs` in `fits`, whose `offset` is `int64_t`. MSVC calls it C4018. Lesson 07 adds `range_fits`, and Lesson 09 retires `fits`.
>
> All three tests pass on their first run, so check that they can fail. In `memory_init`, change `index->back = block.capacity;` to `block.capacity - 1` and rerun: `SetsCursors` fails at its last check (clang: `Actual : 256 vs 255`). Restore it.

## Create the memory library and add it to the build

Three new files. `memory.h` declares what the engine and the host share about a block. `memory.c` implements it. `memory_test.c` holds this lesson's tests and the next few lessons' tests. The library files go in `memorymigration/memory/`, the test file in `memorymigration/memory_test/`, like `arena.c` and `arena_test.c`.

Create the header. `MemoryBlock` groups a base pointer and a capacity. It doesn't own or copy the bytes: whoever made the block (the host, or a test) owns them. `Memory` is the header the engine stores at byte zero of the block.

```c file:memorymigration/memory/memory.h
#ifndef MEMORY_H
#define MEMORY_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    unsigned char *base;
    size_t capacity;
} MemoryBlock;

typedef struct {
    size_t front;
    size_t back;
} Memory;

/* Returns false if block.base is NULL or the block is too small.
   Otherwise, block.base must point to suitably aligned writable storage
   of at least block.capacity bytes. */
bool memory_init(MemoryBlock block);

#endif
```

No `extern "C"` block: the tests are C99 now, so the header never meets a C++ compiler.

Create the source with a stub. It compiles, links, and fails, so the first red comes from an assertion rather than from the linker:

```c file:memorymigration/memory/memory.c
#include "memory.h"

bool memory_init(MemoryBlock block)
{
    (void)block;
    return false;
}
```

Create the test file with its includes only. `test_arena.h` brings in `Arena` and `arena_alloc`.

```c file:memorymigration/memory_test/memory_test.c
#include "utest.h"
#include "memory.h"
#include "test_arena.h"
```

Now open `memorymigration/memory/builder.c` and add the files to Lesson 04's lists. In `TEST_SOURCES`, add two lines directly before `PLATFORM_SOURCE`, which stays last. In `TEST_HEADERS`, add `memory.h` after `builder.h`:

```c file:memorymigration/memory/builder.c
#define TEST_SOURCES                \
    // ... existing lines through LIBRARY "builder.c" ...
    TESTS "memory_test.c",          \
    LIBRARY "memory.c",             \
    PLATFORM_SOURCE

// ... existing test_compile_command and test_compile_command_count ...

#define TEST_HEADERS                \
    // ... existing lines through LIBRARY "builder.h" ...
    LIBRARY "memory.h",             \
    "platform.h",                   \
    // ... existing error.h and engine_string.h lines ...
```

The `// ...` lines mark code you keep; don't type them into the macro. Every line except the last ends with `\`.

`build.exe` carries its own compiled copy of these lists (Lesson 04 §3), so rebuild it. If `build watch` is running, stop it with Ctrl+C first. Then run the bootstrap script, which rebuilds the builder and runs the tests once: `build.bat` on Windows, `./build.sh` on POSIX. To keep watching afterwards, pass the argument through: `build.bat watch` or `./build.sh watch`.

> [!success] Green
> The same tests as at the end of Lesson 04 pass, plus nothing new: `memory_test.c` has no tests yet. `Watch.EveryWatchedFileExists` now also checks that `memorymigration/memory/memory.h` exists.

**Common failures**

- `Watch.EveryWatchedFileExists` fails with a `Message :` naming `memory.h`: the path in `TEST_HEADERS` has a typo, or the file is somewhere else.
- `cannot open source file` (MSVC `C1083`) or `no such file or directory` for `memory_test.c`: you listed it before creating it, or it's in `memorymigration/memory/` instead of `memory_test/`.
- The new files seem to be ignored, and a later test you add never runs: `build.exe` still has the old lists. Rerun the bootstrap script.

To see only this lesson's tests after a build, filter by set:

```bat
out\memory_test.exe --filter=MemoryInit.*
```

```sh
out/memory_test '--filter=MemoryInit.*'
```

## 1. Initialize one valid block

Append the first test to `memory_test.c`. It takes 256 bytes from the shared test arena: reset first, then allocate, as Lesson 03 §5 set up. If `memory_init` returned `false`, the header would be unwritten poison, so `ASSERT_TRUE` returns from the test before anything reads it ([utest.h README](https://github.com/sheredom/utest.h): `ASSERT_*` stops the test, `EXPECT_*` keeps going).

```c file:memorymigration/memory_test/memory_test.c
// ... existing includes ...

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

    /* Do not read the header unless initialization succeeded. */
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;
    EXPECT_EQ(sizeof(Memory), index->front);
    EXPECT_EQ(block.capacity, index->back);
}
```

> [!failure] Red
> Save, or run `build.exe` (POSIX: `./build`). The stub returns `false`, so the second `ASSERT_TRUE` fails and the test returns before reading the header:
>
> ```text
> [ RUN      ] MemoryInit.SetsCursors
> memorymigration/memory_test/memory_test.c:17: Failure
>   Expected : true
>     Actual : false
> [  FAILED  ] MemoryInit.SetsCursors (…ns)
> ```
>
> Your line number may differ.

> [!success] Green
> In `memorymigration/memory/memory.c`, replace the stub body with these lines. At this checkpoint the caller supplies valid storage. The header is the only occupied part of the block.

```c file:memorymigration/memory/memory.c
bool memory_init(MemoryBlock block)
{
    Memory *index = (Memory *)block.base;
    *index = (Memory){.front = sizeof(Memory), .back = block.capacity};
    return true;
}
```

Run the tests again: `front` points just past the header and `back` is the full capacity.

## 2. Reject a block that's too small

Append this case. It uses Lesson 03's safe-red trick: **real storage, smaller advertised capacity**. The arena hands out room for a full header, but the block claims one byte less. So the first failing run writes the header into bytes the test owns, and the red comes from an assertion, not from writing past an allocation.

The last check uses the poison. `test_arena_reset` filled the arena with `0xCD`, so byte zero still reads `0xCD` unless `memory_init` wrote something there. That turns "without writing a header" from a promise into a check.

```c file:memorymigration/memory_test/memory_test.c
// ... existing MemoryInit.SetsCursors test ...

UTEST(MemoryInit, RejectsUndersizedBlock)
{
    Arena *arena = test_arena_reset();
    /* Real storage for a whole header; advertise one byte less. */
    MemoryBlock block = {
        .base = arena_alloc(arena, sizeof(Memory), 16),
        .capacity = sizeof(Memory) - 1,
    };
    ASSERT_TRUE(block.base != NULL);

    EXPECT_FALSE(memory_init(block));
    /* Still poison: a rejected block gets no header. */
    EXPECT_EQ(0xCD, block.base[0]);
}
```

> [!failure] Red
> The function returns `true`, and it wrote the header:
>
> ```text
> memorymigration/memory_test/memory_test.c:33: Failure
>   Expected : false
>     Actual : true
> memorymigration/memory_test/memory_test.c:35: Failure
>   Expected : (0xCD) == (block.base[0])
>     Actual : 205 vs 16
> ```
>
> `205` is `0xCD`. `16` is the low byte of `front = sizeof(Memory)` on a little-endian machine (x64 and ARM64). Under MSVC the second failure prints only `Failure (Expected == Actual)`, without the values ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60) explains why).

> [!success] Green
> Insert this guard before the write to `index` and rerun both cases.

```c file:memorymigration/memory/memory.c
bool memory_init(MemoryBlock block)
{
    if (block.capacity < sizeof(Memory)) {
        return false;
    }

    // ... (keep the Memory header write and return true)
}
```

## 3. Reject a null address before writing

The current implementation would dereference a null pointer. Don't deliberately execute that undefined behavior. Add a temporary `if (!block.base) { return true; }` branch after the capacity guard, before the cast, so the next test can **fail safely**. Append this case:

```c file:memorymigration/memory_test/memory_test.c
// ... existing MemoryInit.RejectsUndersizedBlock test ...

UTEST(MemoryInit, RejectsNullBlock)
{
    MemoryBlock block = {.base = NULL, .capacity = 256};
    EXPECT_FALSE(memory_init(block));
}
```

This test needs no memory, so it doesn't reset the arena.

> [!failure] Red
> `RejectsNullBlock` reports `Expected : false` / `Actual : true`.

> [!success] Green
> Return `false` instead, and move the null check to the top, so each rule is its own `if`:

```c file:memorymigration/memory/memory.c
bool memory_init(MemoryBlock block)
{
    if (block.base == NULL) {
        return false;
    }
    if (block.capacity < sizeof(Memory)) {
        return false;
    }

    // ... (keep the Memory header write and return true)
}
```

Run `out\memory_test.exe --filter=MemoryInit.*` (POSIX: `out/memory_test '--filter=MemoryInit.*'`): expect `[  PASSED  ] 3 tests.`, and the full `build` run still passes.

| If you see… | Check… |
| --- | --- |
| `cannot open include file 'memory.h'` (MSVC `C1083`) or `'memory.h' file not found` | The header is in `memorymigration/memory/`. The test build passes `/I memorymigration\memory` (`-I memorymigration/memory`) from `test_compile_command`. |
| `unresolved external symbol memory_init` (MSVC `LNK2019`) or `undefined reference to 'memory_init'` | `LIBRARY "memory.c"` is in `TEST_SOURCES`, and you reran the bootstrap script after editing the list. |
| `MemoryInit.*` runs no tests | `TESTS "memory_test.c"` is in `TEST_SOURCES`, and `build.exe` was rebuilt. `out\memory_test.exe --list-tests` shows every registered name. |
| `RejectsUndersizedBlock` fails only at `0xCD` | `memory_init` writes before its capacity check. Both guards must come before the cast. |

**Predict, then verify.** In `MemoryInit.SetsCursors`, temporarily change `capacity` from `256` to `512`. Predict which cursor changes before rerunning: `front` stays at `sizeof(Memory)` and `back` becomes `512`. Restore the capacity and rerun the set. This checks your understanding of what each cursor measures, not just whether the solution builds.

## What you proved

- `memory_init` writes a header with `front` just past itself and `back` at the block's end, on bytes the test took from the shared arena.
- A null block and an undersized block are rejected, and the poison shows the undersized one got no header.
- The memory library and its tests are in the builder's lists, so `build` and `build watch` pick them up.

What you haven't proved: nothing reads or moves state yet. Move on once valid storage initializes and both invalid inputs are rejected. **Next:** [06 · First memory migration test](06-first-memory-migration-test.md) adds its tests to this same `memory_test.c`.
