# 04 · Watch: rebuild and rerun the tests when a file changes

> [!info] What you'll accomplish
> 🚚 **Move** the builder's logic out of `build.c` into `builder.c`, so the test program can test it like any other library file.
>
> 🧵 **Test-drive** `build_command`, which joins the compiler's arguments into one arena-backed command line.
>
> ⏱️ **Test-drive** change detection as small functions over timestamps: `first_changed`, `should_rebuild`, and `watch_snapshot`.
>
> 👀 **Run** `build watch` in a terminal: save a test file, and a red or green result appears about a second later.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [03](03-lifetimes-tutorial.md). You need, from Lesson 01, `file_time`, `run_process`, `sleep_ms`, `create_directory`, `create_file`, `close_file`, `reserve_pages`, and `commit_pages` in `platform.h` with `msvc.c` and `posix.c`; from Lesson 02, `arena_init` and `arena_alloc`; from Lesson 03, `test_arena_reset()` and a `test_main.c` that initializes the shared test arena. Run every command from the repository root: in the **x64 Native Tools Command Prompt for VS** on Windows, or any terminal with `cc` on macOS or Linux.

## Where this fits

Your loop today is: edit, switch to the terminal, run `build.exe` (or `./build`), read the result. That's fine for one test. It's tedious for the stub, fake, triangulate rhythm, where you run the tests every minute or two.

This lesson makes the builder watch your source files and rerun the tests when one changes. It's the same idea as the engine's end goal at a smaller scale: in Lesson 18, the host notices a changed engine source, runs this builder, and reloads the result. The watcher you write here is that loop's first, simplest form. It polls file timestamps with the `file_time` you wrote in Lesson 01.

To get there, the builder needs real functions, not one macro string. And functions with logic get tests. So the first job is to move the builder's logic into `memorymigration/memory/builder.c`, which both `build.c` and the test program compile:

```text
build.c                              main: parse argv, build once or watch   (not unit-tested)
  #include "msvc.c" / "posix.c"
  #include "memorymigration/memory/arena.c"
  #include "memorymigration/memory/builder.c"
memorymigration/memory/builder.h     declarations, TEST_EXE
memorymigration/memory/builder.c     file lists + build_command, first_changed, should_rebuild, watch_snapshot
memorymigration/memory_test/builder_test.c   tests for those four functions
```

`build.c` includes `.c` files directly. That's a *unity build*: one translation unit, so `build.bat` and `build.sh` stay a single compiler command. The test program compiles the same `builder.c` separately, from its file list.

## 1. Create `builder.c` and add it to the test build

Start with a stub that compiles and fails. A linker error isn't a useful red, so the function exists from the first run.

Create the header. It includes `platform.h` with a path relative to the header itself, so the include resolves from the tests and from `build.c` alike, whatever `/I` flags are set:

```c file:memorymigration/memory/builder.h
#ifndef BUILDER_H
#define BUILDER_H

#include <stdbool.h>
#include <stddef.h>

#include "arena.h"
/* Relative to this header, so it resolves from build.c and from the tests alike. */
#include "../../platform.h"

bool build_command(Arena *arena, const char *const *parts, size_t count, String *out);

#endif
```

Create the source with a stub that always fails:

```c file:memorymigration/memory/builder.c
#include <stdio.h>
#include <string.h>

#include "builder.h"

bool build_command(Arena *arena, const char *const *parts, size_t count, String *out)
{
    (void)arena;
    (void)parts;
    (void)count;
    (void)out;
    return false;
}
```

`<stdio.h>` is there for `SET_ERROR`, which expands to `snprintf`; you'll use it in §6.

Now open `build.c`. Lessons 01 to 03 left the file list in the `COMPILE_TESTS` macro, with the platform file last. In **both** branches, add two lines directly before the platform line:

```c file:build.c
#ifdef _WIN32
// ... existing COMPILE_TESTS lines through test_arena_test.c ...
    " memorymigration\\memory_test\\builder_test.c"                       \
    " memorymigration\\memory\\builder.c"                                 \
    " msvc.c"
#else
// ... existing COMPILE_TESTS lines through test_arena_test.c ...
    " memorymigration/memory_test/builder_test.c"                         \
    " memorymigration/memory/builder.c"                                   \
    " posix.c"
#endif
```

## 2. Test-drive `build_command`

`run_process` takes one `String`: the whole command line. On Windows it ends up in [`CreateProcessA`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessa), which wants a NUL-terminated string; on POSIX it ends up in `sh -c`. So `build_command` joins an array of words (`"cc"`, `"-o"`, `"out/memory_test"`) with single spaces, writes a NUL after the last byte, and returns a `String` that points into the arena. The `length` doesn't count the NUL.

The command is built from an array, not typed as one string, because the watcher in §6 needs the same file paths as a list. One list, two uses.

### 2.1 One part

Create the test file:

```c file:memorymigration/memory_test/builder_test.c
#include <string.h>

#include "utest.h"
#include "builder.h"
#include "test_arena.h"

UTEST(Builder, OnePartIsTheWholeCommand)
{
    Arena *arena = test_arena_reset();
    const char *const parts[] = { "cc" };
    String command = {0};

    ASSERT_TRUE(build_command(arena, parts, 1, &command));
    EXPECT_STREQ("cc", command.data);
    EXPECT_EQ(strlen("cc"), command.length);
}
```

`build.c` changed, so rerun the bootstrap script: `build.bat` on Windows, `./build.sh` on POSIX.

> [!failure] Red
> Expect, among your earlier passing tests:
>
> ```text
> [ RUN      ] Builder.OnePartIsTheWholeCommand
> memorymigration/memory_test/builder_test.c:13: Failure
>   Expected : true
>     Actual : false
> [  FAILED  ] Builder.OnePartIsTheWholeCommand
> ```
>
> MSVC prints `builder_test.c:13: Failure (Expected == Actual)` without the values (Lesson 00 §2). The builder exits `1`.

Fake it. Return the only part as it is:

```c file:memorymigration/memory/builder.c
bool build_command(Arena *arena, const char *const *parts, size_t count, String *out)
{
    (void)arena;
    (void)count;
    /* Fake: correct only for a single part, and not in the arena yet. */
    *out = (String){ .data = parts[0], .length = strlen(parts[0]) };
    return true;
}
```

> [!success] Green
> Run `build.exe` (or `./build`). All tests pass. From here until §3, only `builder.c` and the tests change, so `build.exe` is enough.

### 2.2 Three parts break the fake

Add a test that needs spaces between parts and checks where the bytes live:

```c file:memorymigration/memory_test/builder_test.c
// ... existing Builder.OnePartIsTheWholeCommand ...

UTEST(Builder, JoinsPartsWithOneSpace)
{
    Arena *arena = test_arena_reset();
    const char *const parts[] = { "cc", "-o", "out/memory_test" };
    String command = {0};

    ASSERT_TRUE(build_command(arena, parts, 3, &command));
    EXPECT_STREQ("cc -o out/memory_test", command.data);
    EXPECT_EQ(strlen("cc -o out/memory_test"), command.length);
    /* 21 characters plus the NUL, all taken from the arena. */
    EXPECT_EQ(22u, arena->used);
}
```

The byte count: `"cc"` (2) + space (1) + `"-o"` (2) + space (1) + `"out/memory_test"` (15) = 21 characters, plus 1 NUL = 22 bytes. With alignment 1 there's no padding, so `used` is exactly 22.

> [!failure] Red
> ```text
> memorymigration/memory_test/builder_test.c:25: Failure
>   Expected : "cc -o out/memory_test"
>     Actual : "cc"
> builder_test.c:26: ... Actual : 21 vs 2
> builder_test.c:28: ... Actual : 22 vs 0
> [  FAILED  ] Builder.JoinsPartsWithOneSpace
> ```

Now write the general version. It measures first and copies second, so a too-small arena fails before any byte is written:

```c file:memorymigration/memory/builder.c
bool build_command(Arena *arena, const char *const *parts, size_t count, String *out)
{
    /* Measure first, so a too-small arena fails before anything is written. */
    size_t length = 0;
    for (size_t i = 0; i < count; i += 1) {
        if (i > 0) {
            length += 1;
        }
        length += strlen(parts[i]);
    }

    /* One more byte for the NUL that run_process and CreateProcessA need. */
    char *text = arena_alloc(arena, length + 1, 1);
    if (text == NULL) {
        return false;
    }

    size_t at = 0;
    for (size_t i = 0; i < count; i += 1) {
        if (i > 0) {
            text[at] = ' ';
            at += 1;
        }
        size_t part_length = strlen(parts[i]);
        memcpy(text + at, parts[i], part_length);
        at += part_length;
    }
    text[at] = '\0';

    *out = (String){ .data = text, .length = length };
    return true;
}
```

> [!success] Green
> `build.exe`. Both `Builder` tests pass, and so does everything before them.

### 2.3 A too-small arena leaves the cursor alone

The builder's arena never runs out in practice, but the contract matters for Lesson 17, where the command grows. Use the "real storage, smaller advertised capacity" trick: allocate 32 real bytes, tell a small arena it has 22, and use 1 of them first.

```c file:memorymigration/memory_test/builder_test.c
// ... existing Builder.JoinsPartsWithOneSpace ...

UTEST(Builder, ArenaTooSmallLeavesCursorAlone)
{
    Arena *arena = test_arena_reset();
    /* Real storage is 32 bytes; advertise 22, so a wrong size check still writes inside it. */
    unsigned char *backing = arena_alloc(arena, 32, 1);
    ASSERT_TRUE(backing != NULL);
    Arena small;
    arena_init(&small, backing, 22);
    /* Use 1 byte first: 22 - 1 = 21 remain, one short of 21 characters + 1 NUL. */
    ASSERT_TRUE(arena_alloc(&small, 1, 1) != NULL);

    const char *const parts[] = { "cc", "-o", "out/memory_test" };
    String command = {0};

    EXPECT_FALSE(build_command(&small, parts, 3, &command));
    EXPECT_EQ(1u, small.used);
}
```

This test passes on the first run: `arena_alloc` already refuses without moving the cursor (Lesson 02). Check that it can fail. Temporarily change `length + 1` to `length` in `build_command` and run `build.exe`. The command now "fits" in 21 bytes, so the test goes red with `Expected : false / Actual : true` and `1 vs 22`; `JoinsPartsWithOneSpace` also fails with `22 vs 21`. The NUL lands at byte 22 of the 32 real bytes, so the red is safe. Restore `length + 1`.

## 3. Move the file lists into `builder.c`

Now replace the `COMPILE_TESTS` string with arrays. The same source paths are needed twice: as compiler arguments, and as files to watch. A macro holding a comma-separated list lets two array initializers share them, so a lesson that adds a file still edits exactly one place.

Add the lists to `builder.c`, between the includes and `build_command`:

```c file:memorymigration/memory/builder.c
#include <stdio.h>
#include <string.h>

#include "builder.h"

#ifdef _WIN32
#define TESTS "memorymigration\\memory_test\\"
#define LIBRARY "memorymigration\\memory\\"
#define PLATFORM_SOURCE "msvc.c"
#else
#define TESTS "memorymigration/memory_test/"
#define LIBRARY "memorymigration/memory/"
#define PLATFORM_SOURCE "posix.c"
#endif

/* Every .c file in the test program, platform file last. A lesson that adds a file adds it here. */
#define TEST_SOURCES                \
    TESTS "test_main.c",            \
    TESTS "bootstrap_test.c",       \
    TESTS "platform_test.c",        \
    TESTS "arena_test.c",           \
    LIBRARY "arena.c",              \
    TESTS "lifetimes_test.c",       \
    TESTS "test_arena.c",           \
    TESTS "test_arena_test.c",      \
    TESTS "builder_test.c",         \
    LIBRARY "builder.c",            \
    PLATFORM_SOURCE

/* Same flags as Lessons 00 and 01, one array element per word. */
const char *const test_compile_command[] = {
#ifdef _WIN32
    "cl", "/nologo", "/std:c11", "/W4", "/Zi", "/Od",
    "/I", "memorymigration\\memory",
    "/Fo:out\\", "/Fd:out\\", "/Fe:" TEST_EXE,
#else
    "cc", "-std=c99", "-Wall", "-Wextra", "-pedantic", "-g",
    "-I", "memorymigration/memory",
    "-o", TEST_EXE,
#endif
    TEST_SOURCES
};
const size_t test_compile_command_count = sizeof(test_compile_command) / sizeof(test_compile_command[0]);

// ... existing build_command ...
```

Make the list match the `.c` files your `COMPILE_TESTS` compiles today, in the same order. The list above is what Lessons 00 to 03 put in the build, plus this lesson's `builder_test.c` and `builder.c`. The flags don't change.

A few details:

- **`"/Fe:" TEST_EXE` is one element.** Adjacent string literals join into one ([C99 §6.4.5 ¶4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), so `cl` gets `/Fe:out\memory_test.exe`, as before.
- **`"/Fo:out\\"` ends in a backslash.** `build_command` puts a space after it, which gives the same `/Fo:out\ /Fd:out\ ` that Lesson 00 typed.
- **`#ifdef` inside an initializer is fine.** The preprocessor runs before the compiler sees the array.
- **`test_compile_command_count` is a `const size_t`, not a macro.** `builder_test.c` and later lessons see only the `extern` declaration, where `sizeof` of an incomplete array wouldn't compile.

Declare the list and `TEST_EXE` in the header, before `build_command`:

```c file:memorymigration/memory/builder.h
// ... existing includes ...

#ifdef _WIN32
#define TEST_EXE "out\\memory_test.exe"
#else
#define TEST_EXE "out/memory_test"
#endif

extern const char *const test_compile_command[];
extern const size_t test_compile_command_count;

bool build_command(Arena *arena, const char *const *parts, size_t count, String *out);
```

Now replace `build.c` entirely. It takes 64 KB of pages from the platform layer (no `malloc`), builds the command once, and runs it:

```c file:build.c
/* First, before any system header: posix.c defines feature-test macros. */
#ifdef _WIN32
#include "msvc.c"
#else
#include "posix.c"
#endif
#include "memorymigration/memory/arena.c"
#include "memorymigration/memory/builder.c"

#include <stdio.h>

int build_and_test(String compile_command)
{
    Error err = {0};
    int exit_code = 0;

    if (!run_process(compile_command, &exit_code, &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    if (exit_code != 0) {
        printf("build: compiling the tests failed (exit code %d)\n", exit_code);
        return 1;
    }

    if (!run_process(S(TEST_EXE), &exit_code, &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    /* utest exits with the number of failed tests; callers only need red or green. */
    if (exit_code != 0) {
        return 1;
    }
    return 0;
}

int main(void)
{
    Error err = {0};
    PlatformPages pages = {0};
    /* 64 KB: the command line plus three small timestamp arrays. */
    size_t bytes = 64u << 10;
    if (!reserve_pages(bytes, &pages, &err) || !commit_pages(&pages, bytes, &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    Arena arena;
    arena_init(&arena, pages.base, pages.committed);

    String compile_command = {0};
    if (!build_command(&arena, test_compile_command, test_compile_command_count, &compile_command)) {
        printf("build: the arena is too small for the compile command\n");
        return 1;
    }
    return build_and_test(compile_command);
}
```

`build.exe` now contains `arena.c`, `builder.c`, and the platform file in one translation unit. The platform file stays first, as in Lesson 01: `posix.c` defines `_DEFAULT_SOURCE` before its includes, and on glibc those macros only count if they come before the first system header anywhere in the unit.

> [!success] Green (refactor)
> `build.c` changed, so run the bootstrap script. Expect the same compiler lines and test results as before §3, and exit status `0`. Nothing new is tested here; the proof is that the output didn't change.

**Common failure:** `cannot open source file` (MSVC `C1083`) or `no such file or directory` for one path means the list has a typo or a file your `COMPILE_TESTS` didn't have. Compare the two lists line by line. From now on, rerun the bootstrap script whenever `build.c` **or the lists in `builder.c`** change: `build.exe` carries its own compiled copy of the lists. Lesson 17 makes the builder notice that and rebuild itself.

## 4. Test-drive `first_changed`

A watcher compares two snapshots of timestamps: one per watched file, in list order. `first_changed` returns the index of the first file whose timestamp differs, or `count` when nothing changed. Returning `count` (one past the last index) means "not found" without a separate flag, like an end iterator.

Declare it in `builder.h`, after `build_command`:

```c file:memorymigration/memory/builder.h
// ... existing build_command declaration ...
size_t first_changed(const FileTimeStamp *before, const FileTimeStamp *after, size_t count);
```

Add a stub at the end of `builder.c`:

```c file:memorymigration/memory/builder.c
// ... existing build_command ...

size_t first_changed(const FileTimeStamp *before, const FileTimeStamp *after, size_t count)
{
    (void)before;
    (void)after;
    (void)count;
    return 0;
}
```

These tests need no files. Timestamps are plain numbers, so the tests use small made-up values.

```c file:memorymigration/memory_test/builder_test.c
// ... existing Builder tests ...

UTEST(Watch, NothingChangedReturnsCount)
{
    const FileTimeStamp before[] = { 10, 20 };
    const FileTimeStamp after[] = { 10, 20 };

    EXPECT_EQ(2u, first_changed(before, after, 2));
}
```

> [!failure] Red
> ```text
> memorymigration/memory_test/builder_test.c:54: Failure
>   Expected : (2u) == (first_changed(before, after, 2))
>     Actual : 2 vs 0
> [  FAILED  ] Watch.NothingChangedReturnsCount
> ```

Fake it: replace the stub's body with `(void)before; (void)after; return count;`.

> [!success] Green
> `build.exe`: passes.

Add a change at the last index:

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch.NothingChangedReturnsCount ...

UTEST(Watch, FindsTheLastFileChanged)
{
    const FileTimeStamp before[] = { 10, 20, 30 };
    const FileTimeStamp after[] = { 10, 20, 31 };

    EXPECT_EQ(2u, first_changed(before, after, 3));
}
```

> [!failure] Red
> `Expected : (2u) == (first_changed(before, after, 3))` / `Actual : 2 vs 3`. The fake always says "nothing changed".

Compare each pair:

```c file:memorymigration/memory/builder.c
size_t first_changed(const FileTimeStamp *before, const FileTimeStamp *after, size_t count)
{
    for (size_t i = 0; i < count; i += 1) {
        /* != rather than >: a file restored from a backup can move back in time. */
        if (before[i] != after[i]) {
            return i;
        }
    }
    return count;
}
```

> [!success] Green
> `build.exe`: both `Watch` tests pass.

The comparison is `!=`, not `>`. Copying an older file over a newer one (restoring a backup, `cp -p`, some version-control operations) gives it an *older* timestamp, and that's still a change you want to test.

Finally, pin down "first":

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch.FindsTheLastFileChanged ...

UTEST(Watch, ReportsTheFirstOfTwoChanges)
{
    const FileTimeStamp before[] = { 10, 20 };
    const FileTimeStamp after[] = { 11, 21 };

    EXPECT_EQ(0u, first_changed(before, after, 2));
}
```

It passes at once. To see it can fail, temporarily loop from the end (`for (size_t i = count; i > 0; i -= 1)`, comparing and returning `i - 1`). The test goes red with `0 vs 1`. Restore the forward loop. The watcher prints the file at this index, and "first in list order" keeps that message stable when you save several files at once.

## 5. Test-drive `should_rebuild`: wait for the save to settle

Editors don't always write a file in one step. Some truncate it and then write it; some write a temporary file, delete the original, and rename the temporary into place. If the watcher rebuilds the moment it sees a new timestamp, it can compile a file that's half written, then rebuild again a moment later.

The fix is a rule over three snapshots:

- `built`: timestamps the last build saw.
- `previous`: timestamps from the last poll.
- `current`: timestamps from this poll.

**Rebuild when something changed since the build (`current` ≠ `built`) and nothing changed since the last poll (`current` = `previous`).** At a 250 ms poll, that waits 250 to 500 ms after the last write: long enough for an editor's save steps, short enough to feel immediate.

![Five polls 250 ms apart for one file. The editor writes at polls 1 and 2, so those polls wait. At poll 3 previous equals current and differs from built, so the watcher rebuilds and copies current into built. Polls 0 and 4 skip.](diagrams/04-watch-settle.svg)

Predict before you read on: at poll 2 above, `current` (26) differs from `built` (20). Why doesn't the watcher rebuild? Because `previous` (25) still differs from `current`: the file moved since the last poll.

Declare the function after `first_changed`:

```c file:memorymigration/memory/builder.h
// ... existing first_changed declaration ...
bool should_rebuild(const FileTimeStamp *built, const FileTimeStamp *previous, const FileTimeStamp *current, size_t count);
```

Stub it to `return false;` at the end of `builder.c`, with `(void)` casts for the four parameters. Then write the outer behavior first, poll 3 from the diagram:

```c file:memorymigration/memory_test/builder_test.c
// ... existing first_changed tests ...

UTEST(Watch, RebuildsOnceTheChangeSettles)
{
    /* The second file changed after the last build, and two polls in a row agree. */
    const FileTimeStamp built[] = { 10, 20 };
    const FileTimeStamp previous[] = { 10, 25 };
    const FileTimeStamp current[] = { 10, 25 };

    EXPECT_TRUE(should_rebuild(built, previous, current, 2));
}
```

> [!failure] Red
> `Expected : true` / `Actual : false` at the `EXPECT_TRUE` line.

Fake it: `return true;`

> [!success] Green
> `build.exe`: passes.

Polls 0 and 4 break the fake:

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch.RebuildsOnceTheChangeSettles ...

UTEST(Watch, SkipsWhenNothingChanged)
{
    const FileTimeStamp built[] = { 10, 20 };
    const FileTimeStamp previous[] = { 10, 20 };
    const FileTimeStamp current[] = { 10, 20 };

    EXPECT_FALSE(should_rebuild(built, previous, current, 2));
}
```

> [!failure] Red
> `Expected : false` / `Actual : true`. A watcher that always says yes rebuilds every 250 ms.

Reuse `first_changed` for the first half of the rule:

```c file:memorymigration/memory/builder.c
bool should_rebuild(const FileTimeStamp *built, const FileTimeStamp *previous, const FileTimeStamp *current, size_t count)
{
    (void)previous;
    bool changed_since_build = first_changed(built, current, count) < count;
    return changed_since_build;
}
```

> [!success] Green
> `build.exe`: both pass.

Polls 1 and 2 break it next:

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch.SkipsWhenNothingChanged ...

UTEST(Watch, WaitsWhileAFileIsStillChanging)
{
    /* Changed since the build, but it moved again since the last poll. */
    const FileTimeStamp built[] = { 10, 20 };
    const FileTimeStamp previous[] = { 10, 25 };
    const FileTimeStamp current[] = { 10, 26 };

    EXPECT_FALSE(should_rebuild(built, previous, current, 2));
}
```

> [!failure] Red
> `Expected : false` / `Actual : true`. This is the half-written-file rebuild.

Add the second half of the rule:

```c file:memorymigration/memory/builder.c
bool should_rebuild(const FileTimeStamp *built, const FileTimeStamp *previous, const FileTimeStamp *current, size_t count)
{
    bool changed_since_build = first_changed(built, current, count) < count;
    if (!changed_since_build) {
        return false;
    }
    /* Still moving between two polls: the editor may be halfway through a save. */
    bool settled = first_changed(previous, current, count) == count;
    return settled;
}
```

> [!success] Green
> `build.exe`: all three `should_rebuild` tests and everything before them pass.

## 6. Test-drive `watch_snapshot`

`watch_snapshot` fills `times[i]` with `file_time(paths[i])` for every path. It's the one watch function that touches the file system. Test it against files the test creates under `out/watch_test/`. That directory is under `out/`, which the watcher never watches, so running these tests inside `build watch` can't trigger another build.

Declare it after `build_command`:

```c file:memorymigration/memory/builder.h
// ... existing build_command declaration ...
bool watch_snapshot(const char *const *paths, size_t count, FileTimeStamp *times, Error *err);
```

Stub it at the end of `builder.c` to `return false;`, with `(void)` casts. The paths are `const char *` rather than `String` because the lists from §3 are C string literals; the function makes each one a `String` for `file_time`.

### 6.1 One file

The test helper creates an empty file through the platform layer. It's a fixture, not engine code, so it stays `static` in the test file:

```c file:memorymigration/memory_test/builder_test.c
// ... existing should_rebuild tests ...

/* Test fixture: an empty file under out/, which the watcher itself never watches. */
static bool make_empty_file(String path, Error *err)
{
    PlatformFile file = {0};
    return create_directory(S("out/watch_test"), err)
        && create_file(path, &file, err)
        && close_file(&file, err);
}

UTEST(Watch, SnapshotReadsOneFileTime)
{
    Error err = {0};
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/a.txt"), &err), err.message);
    FileTimeStamp expected = 0;
    ASSERT_TRUE_MSG(file_time(S("out/watch_test/a.txt"), &expected, &err), err.message);

    const char *const paths[] = { "out/watch_test/a.txt" };
    FileTimeStamp times[1] = {0};

    ASSERT_TRUE_MSG(watch_snapshot(paths, 1, times, &err), err.message);
    EXPECT_EQ(expected, times[0]);
}
```

The expected value comes from `file_time` itself, read right before the snapshot. The test doesn't care what the clock says, only that the snapshot reads the same value.

> [!failure] Red
> `Expected : true` / `Actual : false` at the `watch_snapshot` line.

Fake it by reading only the first path:

```c file:memorymigration/memory/builder.c
bool watch_snapshot(const char *const *paths, size_t count, FileTimeStamp *times, Error *err)
{
    (void)count;
    /* Fake: reads only the first path. */
    String path = { .data = paths[0], .length = strlen(paths[0]) };
    return file_time(path, &times[0], err);
}
```

> [!success] Green
> `build.exe`: passes.

### 6.2 Every file

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch.SnapshotReadsOneFileTime ...

UTEST(Watch, SnapshotReadsEveryFileTime)
{
    Error err = {0};
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/a.txt"), &err), err.message);
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/b.txt"), &err), err.message);
    FileTimeStamp expected_a = 0;
    FileTimeStamp expected_b = 0;
    ASSERT_TRUE_MSG(file_time(S("out/watch_test/a.txt"), &expected_a, &err), err.message);
    ASSERT_TRUE_MSG(file_time(S("out/watch_test/b.txt"), &expected_b, &err), err.message);

    const char *const paths[] = { "out/watch_test/a.txt", "out/watch_test/b.txt" };
    FileTimeStamp times[2] = {0};

    ASSERT_TRUE_MSG(watch_snapshot(paths, 2, times, &err), err.message);
    EXPECT_EQ(expected_a, times[0]);
    EXPECT_EQ(expected_b, times[1]);
}
```

> [!failure] Red
> ```text
> memorymigration/memory_test/builder_test.c:140: Failure
>   Expected : (expected_b) == (times[1])
>     Actual : 1796211741305096613 vs 0
> ```
>
> Your large number differs: it's nanoseconds since 1970 on POSIX, 100 ns ticks since 1601 on Windows (Lesson 01).

Loop over every path:

```c file:memorymigration/memory/builder.c
bool watch_snapshot(const char *const *paths, size_t count, FileTimeStamp *times, Error *err)
{
    for (size_t i = 0; i < count; i += 1) {
        String path = { .data = paths[i], .length = strlen(paths[i]) };
        if (!file_time(path, &times[i], err)) {
            return false;
        }
    }
    return true;
}
```

> [!success] Green
> `build.exe`: both snapshot tests pass.

### 6.3 A missing file names itself

When a snapshot fails, the watcher has to say *which* file it couldn't read. Lesson 01's error starts with the platform call: `open_file: open("…") failed: …` on POSIX, `open_file: CreateFileA("…") failed, err=2` on Windows. Make `watch_snapshot` lead with the path from the list:

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch.SnapshotReadsEveryFileTime ...

UTEST(Watch, SnapshotNamesTheMissingFile)
{
    Error err = {0};
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/a.txt"), &err), err.message);
    /* Never created, so file_time fails on the second path. */
    const char *const missing = "out/watch_test/never_created.txt";
    const char *const paths[] = { "out/watch_test/a.txt", missing };
    FileTimeStamp times[2] = {0};

    EXPECT_FALSE(watch_snapshot(paths, 2, times, &err));
    /* The message starts with the path, so the watcher can say which file it is waiting for. */
    EXPECT_EQ(0, strncmp(err.message, missing, strlen(missing)));
}
```

> [!failure] Red
> `Expected : (0) == (strncmp(err.message, missing, strlen(missing)))` / `Actual : 0 vs -5` (the second number varies). If your Lesson 01 message already starts with the bare path, this passes at once; do the mutation check below instead.

Prefix the message. `file_time` writes into a separate `Error`, because `snprintf` mustn't read from the buffer it's writing into ([C99 §7.19.6.5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf): copying between overlapping objects is undefined):

```c file:memorymigration/memory/builder.c
bool watch_snapshot(const char *const *paths, size_t count, FileTimeStamp *times, Error *err)
{
    for (size_t i = 0; i < count; i += 1) {
        String path = { .data = paths[i], .length = strlen(paths[i]) };
        /* A separate Error: snprintf must not read the buffer it is writing. */
        Error cause = {0};
        if (!file_time(path, &times[i], &cause)) {
            SET_ERROR(err, "%s: %s", paths[i], cause.message);
            return false;
        }
    }
    return true;
}
```

> [!success] Green
> `build.exe`: all snapshot tests pass.

Mutation check: delete the `return false;` inside the loop. `EXPECT_FALSE(watch_snapshot(...))` goes red with `Actual : true`, because a missing file would otherwise look like a successful snapshot. Restore it.

### 6.4 Every listed file exists

The watcher watches the compiled sources plus the headers they include. Headers aren't compiler arguments, but editing `arena.h` changes the test program just as much. Add a second list to `builder.c`, after `test_compile_command_count`:

```c file:memorymigration/memory/builder.c
// ... existing test_compile_command and test_compile_command_count ...

/* Headers are not compiled on their own, but editing one changes the test program. */
#define TEST_HEADERS                \
    TESTS "utest.h",                \
    TESTS "test_arena.h",           \
    LIBRARY "arena.h",              \
    LIBRARY "builder.h",            \
    "platform.h",                   \
    "error.h",                      \
    "engine_string.h"

const char *const watched_files[] = { TEST_SOURCES, TEST_HEADERS };
const size_t watched_file_count = sizeof(watched_files) / sizeof(watched_files[0]);
```

Declare them in `builder.h` after `test_compile_command_count`:

```c file:memorymigration/memory/builder.h
// ... existing extern const size_t test_compile_command_count; ...
extern const char *const watched_files[];
extern const size_t watched_file_count;
```

`build.c` isn't watched: changing it means rebuilding `build.exe` itself, which a running `build.exe` can't do yet (Lesson 17).

A typo in a list is the most likely mistake in a later lesson, so test the list itself:

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch.SnapshotNamesTheMissingFile ...

UTEST(Watch, EveryWatchedFileExists)
{
    Arena *arena = test_arena_reset();
    FileTimeStamp *times = arena_alloc(arena, sizeof(*times) * watched_file_count, sizeof(*times));
    ASSERT_TRUE(times != NULL);
    Error err = {0};

    /* Paths are relative to the repository root, which is where build runs the tests. */
    EXPECT_TRUE_MSG(watch_snapshot(watched_files, watched_file_count, times, &err), err.message);
}
```

The alignment argument is `sizeof(*times)`: a `uint64_t`'s alignment never exceeds its size, and 8 is a power of two, so it's always valid without C11's `_Alignof`.

The lists changed, so run the bootstrap script. The test passes. Mutation check: misspell `"arena.h"` as `"arena.hh"` in `TEST_HEADERS` and run `build.exe`:

```text
[ RUN      ] Watch.EveryWatchedFileExists
memorymigration/memory_test/builder_test.c:165: Failure
  Expected : true
    Actual : false
   Message : memorymigration/memory/arena.hh: open_file: open("memorymigration/memory/arena.hh") failed: No such file or directory
```

The message starts with the path, thanks to §6.3. Restore the spelling. This test reads paths relative to the current directory, so run `out\memory_test.exe` from the repository root, as `build` does.

## 7. Write the watch loop

The loop goes in `build.c` and has no unit tests. Every decision in it already has one: `should_rebuild` decides when, `first_changed` decides what to report, `watch_snapshot` reads the disk. What's left is sleeping, printing, and calling the compiler. Testing that would mean faking time and processes to check a dozen lines of glue. The checkpoint in §8 exercises it for real, as the host's own watcher in `devenv.exe` will be checked in Lesson 18.

Replace `build.c` entirely:

```c file:build.c
/* First, before any system header: posix.c defines feature-test macros. */
#ifdef _WIN32
#include "msvc.c"
#else
#include "posix.c"
#endif
#include "memorymigration/memory/arena.c"
#include "memorymigration/memory/builder.c"

#include <stdio.h>
#include <string.h>

/* Fast enough to feel instant, slow enough that an idle watcher costs nothing. */
#define POLL_MS 250

int build_and_test(String compile_command)
{
    Error err = {0};
    int exit_code = 0;

    if (!run_process(compile_command, &exit_code, &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    if (exit_code != 0) {
        printf("build: compiling the tests failed (exit code %d)\n", exit_code);
        return 1;
    }

    if (!run_process(S(TEST_EXE), &exit_code, &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    /* utest exits with the number of failed tests; callers only need red or green. */
    if (exit_code != 0) {
        return 1;
    }
    return 0;
}

void print_result(int result)
{
    if (result == 0) {
        printf("==== PASS: watching %zu files, Ctrl+C to stop ====\n", watched_file_count);
    } else {
        printf("==== FAIL: watching %zu files, Ctrl+C to stop ====\n", watched_file_count);
    }
}

int watch(Arena *arena, String compile_command)
{
    size_t count = watched_file_count;
    size_t bytes = sizeof(FileTimeStamp) * count;
    FileTimeStamp *built = arena_alloc(arena, bytes, sizeof(FileTimeStamp));
    FileTimeStamp *previous = arena_alloc(arena, bytes, sizeof(FileTimeStamp));
    FileTimeStamp *current = arena_alloc(arena, bytes, sizeof(FileTimeStamp));
    if (built == NULL || previous == NULL || current == NULL) {
        printf("watch: no room for %zu timestamps\n", count);
        return 1;
    }

    Error err = {0};
    /* Missing at startup means a typo in the list, not an editor mid-save: stop. */
    if (!watch_snapshot(watched_files, count, built, &err)) {
        printf("watch: %s\n", err.message);
        return 1;
    }
    memcpy(previous, built, bytes);
    print_result(build_and_test(compile_command));

    bool waiting = false;
    for (;;) {
        /* When stdout is a pipe or file it is fully buffered; show this round's output now. */
        fflush(stdout);
        sleep_ms(POLL_MS);

        if (!watch_snapshot(watched_files, count, current, &err)) {
            /* Usually an editor between removing and renaming a file; say so once. */
            if (!waiting) {
                printf("watch: waiting for %s\n", err.message);
                waiting = true;
            }
            continue;
        }
        waiting = false;

        if (should_rebuild(built, previous, current, count)) {
            size_t changed = first_changed(built, current, count);
            printf("\n==== %s changed ====\n", watched_files[changed]);
            /* Record what this build saw: a red build waits for the next save instead of looping. */
            memcpy(built, current, bytes);
            print_result(build_and_test(compile_command));
        }
        memcpy(previous, current, bytes);
    }
}

int main(int argc, char **argv)
{
    Error err = {0};
    PlatformPages pages = {0};
    /* 64 KB: the command line plus three small timestamp arrays. */
    size_t bytes = 64u << 10;
    if (!reserve_pages(bytes, &pages, &err) || !commit_pages(&pages, bytes, &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    Arena arena;
    arena_init(&arena, pages.base, pages.committed);

    String compile_command = {0};
    if (!build_command(&arena, test_compile_command, test_compile_command_count, &compile_command)) {
        printf("build: the arena is too small for the compile command\n");
        return 1;
    }

    if (argc == 1) {
        return build_and_test(compile_command);
    }
    if (argc == 2 && strcmp(argv[1], "watch") == 0) {
        return watch(&arena, compile_command);
    }
    printf("usage: build [watch]\n");
    return 2;
}
```

What to notice:

- **Everything is allocated once, before the loop.** The command line and the three timestamp arrays live in the arena for the whole run, so the loop allocates nothing. At 18 watched files, that's 3 × 18 × 8 = 432 bytes of timestamps.
- **`built` takes the snapshot that triggered the build, not a fresh one taken afterwards.** If you save again *while* the compiler runs, the next poll sees a timestamp newer than `built` and builds again. A snapshot taken after the build would hide that save. And because `built` now matches the disk, a red build doesn't retrigger itself: it waits for your next save. That's the loop at poll 4 in the §5 diagram.
- **A failed snapshot isn't fatal inside the loop.** At startup it is: a missing file there is a typo in the list. Inside the loop, it's usually an editor that has removed the old file and not yet renamed the new one into place (Vim's [`'backupcopy'`](https://vimhelp.org/options.txt.html#%27backupcopy%27) set to `no` saves this way, and so do editors that offer "atomic" or "safe" saves). POSIX [`rename`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/rename.html) replaces a file in one step, but a delete-then-rename leaves a gap. The loop skips that poll and keeps `previous` as it was, so the next successful poll sees a change and waits one more poll for it to settle. The message prints once per streak, so a file you really deleted shows up as a message rather than a spinning loop.
- **`fflush(stdout)` before each sleep.** In a console, `stdout` is flushed line by line. When you pipe it (to `tee`, or into an editor's task panel), it's fully buffered ([C99 §7.19.3 ¶7](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), and the `==== FAIL` line would wait for the *next* build. Lesson 01's `run_process` already flushes before it starts a child, which keeps your lines and the compiler's in order.
- **Ctrl+C needs no code.** The console sends it to every process attached to it ([Windows](https://learn.microsoft.com/en-us/windows/console/ctrl-c-and-ctrl-break-signals)) or to the terminal's foreground process group (POSIX). The default action ends the watcher and any compiler or test program it's running.
- **`watch` never returns after the loop starts.** `for (;;)` has no `break`, so neither compiler warns about a missing `return`.

## 8. Checkpoint: red within a second, green again

`build.c` changed, so run the bootstrap script once more. Then start the watcher in its own terminal:

```text
build.exe watch          (Windows)
./build watch            (macOS, Linux)
```

It builds and tests once, then waits:

```text
[==========] Running 46 test cases.
...
[  PASSED  ] 46 tests.
==== PASS: watching 18 files, Ctrl+C to stop ====
```

Your test count depends on how many tests Lessons 01 to 03 left you; 18 files is the list above.

Open `memorymigration/memory_test/bootstrap_test.c` in your editor, change `ASSERT_EQ(2, 1 + 1)` to `ASSERT_EQ(3, 1 + 1)`, and save.

> [!failure] Red
> About a second after the save, without touching the terminal:
>
> ```text
> ==== memorymigration/memory_test/bootstrap_test.c changed ====
> [==========] Running 46 test cases.
> ...
> memorymigration/memory_test/bootstrap_test.c:6: Failure
>   Expected : (3) == (1 + 1)
>     Actual : 3 vs 2
> [  FAILED  ] Bootstrap.RunsATest
> ...
> ==== FAIL: watching 18 files, Ctrl+C to stop ====
> ```
>
> On Windows, `cl` first lists each source file it compiles, and the failure line is `memorymigration\memory_test\bootstrap_test.c:6: Failure (Expected == Actual)`. The watcher keeps running.

> [!success] Green
> Change it back to `ASSERT_EQ(2, 1 + 1)` and save. A second `changed` block ends in `==== PASS`.

Where the second goes: up to 250 ms until the next poll sees the change, 250 ms more for the settle rule, then the compile. In verification on macOS, the red line appeared 0.9 s after the save and the green 1.1 s after the fix. A slower compile shows up directly in that number.

Stop the watcher with Ctrl+C.

**Common failures**

- **`LNK1104: cannot open file 'out\memory_test.exe'` (Windows).** The test program is still running or open in a debugger such as RAD Debugger, and Windows won't let the linker replace a running executable. The watcher prints `build: compiling the tests failed (exit code 2)`, then `==== FAIL`, and keeps watching. Close the debugger, then save any watched file again: `built` already matches the failed attempt, so the watcher waits for a new change.
- **Nothing happens after a save.** The file you edited isn't in `watched_files`, or you edited the lists and didn't restart: the running `build.exe` still has the old lists compiled in. Ctrl+C, run the bootstrap script, and start `watch` again.
- **`watch: memorymigration/...: ... failed` right at startup, then exit.** A path in the list doesn't exist. `Watch.EveryWatchedFileExists` catches the same thing; run `build.exe` once to see which.
- **Two builds for one save.** Your editor took longer than one poll interval between its write steps. Raise `POLL_MS` to 500 and rerun the bootstrap script.

## 9. Polling now, native notifications later

Every 250 ms the watcher opens 18 files to read their timestamps. That's a negligible cost for a few dozen files, and it works the same everywhere `file_time` works. Each operating system also has a push API that reports changes without polling:

- Windows: [`ReadDirectoryChangesW`](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-readdirectorychangesw)
- Linux: [`inotify`](https://man7.org/linux/man-pages/man7/inotify.7.html)
- macOS: [File System Events](https://developer.apple.com/documentation/coreservices/file_system_events)

Each of these has its own API shape, buffering, and overflow behavior, and each would need its own implementation behind `platform.h`. Polling needs nothing new and is what the host's reload loop starts with too. If the watched set grows into hundreds of files, or you want lower latency than one poll, put a `wait_for_change` function behind the platform boundary and keep `should_rebuild`: the settle rule still applies to the events those APIs deliver.

Timestamp resolution matters less than it seems: NTFS stores [100 ns ticks](https://learn.microsoft.com/en-us/windows/win32/sysinfo/file-times), APFS and ext4 store nanoseconds. FAT's write time has 2-second resolution, so two saves within 2 seconds on a FAT USB stick can look like one. The repository shouldn't live there anyway.

## 10. Predict, then check

With the watcher running, save `memorymigration/memory/arena.h` without changing it (in most editors, `:w` or Ctrl+S on an unmodified buffer still writes). Predict: does the watcher rebuild, and which file does it name?

It rebuilds and names `memorymigration/memory/arena.h`: saving rewrites the file and updates its timestamp even when the bytes are the same. The watcher compares timestamps, not contents. Comparing contents would need a hash of every file each poll. Lesson 17's builder decides what to rebuild by comparing source timestamps with output timestamps instead.

## What you proved

- `build_command` joins words into one NUL-terminated, arena-backed command line, and fails without moving the cursor when the arena is too small.
- `first_changed`, `should_rebuild`, and `watch_snapshot` are public, test-driven functions. The rebuild rule waits for two polls that agree, so a multi-step save builds once.
- The file lists are data in `builder.c`, and a test checks that every listed file exists.
- `build watch` turns a save into a red or green result in about a second, survives a locked executable on Windows and a file briefly missing during a save, and stops with Ctrl+C.

What you haven't proved: the loop itself has no unit test, only the §8 run. And `build.exe` doesn't notice changes to `build.c` or to its own lists; Lesson 17 makes it rebuild itself.

**Next:** [05 · Memory init](05-memory-init-tutorial.md). Start `build watch` before you begin; every red and green in the rest of the roadmap now appears as you save.

## Sources and further reading

- sheredom, [`utest.h`](https://github.com/sheredom/utest.h): the end of `utest_main` returns the number of failed tests, which is why `build_and_test` maps any nonzero status to `1`.
- Microsoft, [`CreateProcessA`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessa): see `lpCommandLine` for why the command line must be a NUL-terminated, writable buffer (Lesson 01's `run_process` makes the writable copy).
- Microsoft, [Linker Tools Error LNK1104](https://learn.microsoft.com/en-us/cpp/error-messages/tool-errors/linker-tools-error-lnk1104): the "file in use" cause is the watcher pitfall above.
- WG14, [C99 draft N1256](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf): §6.4.5 for string literal concatenation, §7.19.3 for when `stdout` is fully buffered.
- Tsoding, [nob.h](https://github.com/tsoding/nob.h): its `nob_cmd_append` builds commands from words, the same idea as `build_command`.
