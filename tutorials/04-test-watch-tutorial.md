# 04 · Watch: give `devenv` tested change detection

> [!info] What you'll accomplish
> 🚚 **Move** the builder's logic out of `build.c` into `builder.c`, so the test program can test it like any other library file.
>
> 🧵 **Test-drive** `build_command`, which joins the compiler's arguments into one arena-backed command line.
>
> ⏱️ **Test-drive** change detection as small functions over timestamps: `first_changed`, `should_rebuild`, `watch_snapshot`, and `directory_time`.
>
> ✂️ **Split** the builder: `build tests` compiles the test program without running it.
>
> 👀 **Improve** `devenv`: replace Lesson 00's untested watch code with those functions, and name the directory that changed.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [03](03-lifetimes-tutorial.md). You need, from Lesson 01, `file_time`, `run_process`, `sleep_ms`, `create_directory`, `create_file`, `close_file`, `reserve_pages`, `commit_pages`, `path_join`, and `load_env` in `platform.h` with `msvc.c` and `posix.c`; from Lesson 02, `arena_init` and `arena_alloc`; from Lesson 03, `test_arena_reset()` and a `test_main.c` that initializes the shared test arena. Run every command from the repository root. Only the bootstrap script still needs the **x64 Native Tools Command Prompt for VS** on Windows; `devenv` and `build.exe` load the compiler paths themselves.

## Where this fits

`devenv` has rerun your tests on every save since Lesson 00. Its watch rule has never been tested, though, and it adds every directory into one number, so it can't say what changed.

This lesson takes that rule apart into small functions with tests, and puts the functions back into `devenv`. You also split the builder's two jobs, compiling and running, so `devenv` can report them separately. Lesson 18 reuses the same functions to watch the engine.

For reloading, `devenv` is half of the engine's end goal, and it's worth being exact about which half. Two different things get detected in this project, by two different programs:

- **A source file changed.** `devenv` notices, and runs `build.exe`. It already does that for the test sources; this lesson tests the rule. Lesson 18 points the same loop at the engine sources.
- **A new DLL appeared.** `host.exe` notices, loads it beside the running one, and migrates the state. The host never compiles anything and never looks at a source file.

The tests you write from Lesson 14 on assert that second half, by calling the functions the host calls. So `devenv`'s loop is how the host's behavior gets checked on every save, long before there is a host.

To get there, the builder needs real functions, not one macro string. And functions with logic get tests. So the first job is to move the builder's logic into `memorymigration/memory/builder.c`, which `build.c`, `devenv.c`, and the test program all compile:

```text
build.c                              main: compile the tests, and run them unless asked not to   (not unit-tested)
  #include "msvc.c" / "posix.c"
  #include "memorymigration/memory/arena.c"
  #include "memorymigration/memory/builder.c"
devenv.c                             main: watch, run build.exe, call the test program           (not unit-tested)
  (the same three includes)
platform.h, msvc.c, posix.c          directory_time
memorymigration/memory/builder.h     declarations, TEST_EXE, BUILDER_EXE
memorymigration/memory/builder.c     file lists + build_command, first_changed, should_rebuild, watch_snapshot
memorymigration/memory_test/builder_test.c   tests for all of them
```

`build.c` and `devenv.c` include `.c` files directly. That's a *unity build*: one translation unit each, so the bootstrap script needs one compiler command per tool. The test program compiles the same `builder.c` separately, from its file list.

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

The command is built from an array, not typed as one string, so later lessons can add a file, a flag, or a whole second command without editing one long macro.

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

Now replace the `COMPILE_TESTS` string with an array. The source list gets its own macro, so a lesson that adds a file edits exactly one place.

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
    if (!load_env()) {
        printf("build: no compiler\n");
        return 1;
    }

    Error err = {0};
    PlatformPages pages = {0};
    /* 64 KB: room for the command line many times over. */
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

**Common failure:** `cannot open source file` (MSVC `C1083`) or `no such file or directory` for one path means the list has a typo or a file your `COMPILE_TESTS` didn't have. Compare the two lists line by line. `build.exe` carries its own compiled copy of the lists. While `devenv` runs, that takes care of itself: it recompiles `build.c`, which includes `builder.c`, on every save. If you run `build.exe` by hand after changing `build.c` or a list, run the bootstrap script first. Lesson 17 makes the builder notice on its own.

## 4. Test-drive `first_changed`

A watcher compares two snapshots of timestamps: one per watched place, in list order. It doesn't matter to these functions whether a place is a file or a directory. `first_changed` returns the index of the first file whose timestamp differs, or `count` when nothing changed. Returning `count` (one past the last index) means "not found" without a separate flag, like an end iterator.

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

It passes at once. To see it can fail, temporarily loop from the end (`for (size_t i = count; i > 0; i -= 1)`, comparing and returning `i - 1`). The test goes red with `0 vs 1`. Restore the forward loop. The watcher prints the place at this index, and "first in list order" keeps that message stable when you save several files at once.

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

`watch_snapshot` fills `times[i]` with `file_time(paths[i])` for a list of individual files. Lesson 17 uses it to ask whether the builder is older than its own sources; `devenv` uses `directory_time` (§6.4) instead. Test it against files the test creates under `out/watch_test/`. That directory is under `out/`, which `devenv` never watches, so running these tests under `devenv` can't trigger another build.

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

When a snapshot fails, the caller has to say *which* file it couldn't read. Lesson 01's error starts with the platform call: `open_file: open("…") failed: …` on POSIX, `open_file: CreateFileA("…") failed, err=2` on Windows. Make `watch_snapshot` lead with the path from the list:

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
    /* The message starts with the path, so the caller can say which file is missing. */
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

### 6.4 A whole directory

Lesson 00's `directory_stamp` is the last untested piece, and it has `#ifdef _WIN32` in the middle of `devenv.c`. Move it behind the platform boundary as `directory_time`. Declare it after `file_time`:

```c file:platform.h
// ... existing file_time declaration ...
/* The sum of the last-write times of the sources directly in this directory. */
bool directory_time(PathView path, FileTimeStamp *out, Error *err);
```

Stub it in `msvc.c` and `posix.c` with `SET_ERROR(err, "directory_time: not implemented"); return false;`, and write the first test:

```c file:memory_test/builder_test.c
// ... existing Watch.SnapshotNamesTheMissingFile ...

UTEST(Watch, DirectoryTimeChangesWhenASourceIsSaved)
{
    Error err = {0};
    FileTimeStamp before = 0;
    FileTimeStamp after = 0;
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/a.c"), &err), err.message);
    ASSERT_TRUE_MSG(directory_time(PATH_LIT("out/watch_test"), &before, &err), err.message);

    /* Longer than one clock tick, as in Lesson 01's Files.FileTimeChangesAfterRewrite. */
    sleep_ms(50);
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/a.c"), &err), err.message);
    ASSERT_TRUE_MSG(directory_time(PATH_LIT("out/watch_test"), &after, &err), err.message);
    EXPECT_NE(before, after);
}
```

> [!failure] Red
> `Message : directory_time: not implemented`.

```c file:msvc.c
// ... existing file_time ...

static bool is_source(const wchar_t *name)
{
    const wchar_t *dot = wcsrchr(name, L'.');
    return dot != NULL && (wcscmp(dot, L".c") == 0 || wcscmp(dot, L".h") == 0 ||
                           wcscmp(dot, L".mem") == 0 || wcscmp(dot, L".inc") == 0);
}

bool directory_time(PathView path, FileTimeStamp *out, Error *err)
{
    char joined[MAX_PATH];
    wchar_t native[MAX_PATH];
    PathView pattern;
    if (!path_join(path, PATH_LIT("*"), CHAR_BUFFER(joined), &pattern, err) ||
        !native_path(pattern, WIDE_BUFFER(native), err)) {
        return false;
    }

    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(native, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        SET_ERROR(err, "directory_time: FindFirstFileW(\"%.*s\") failed, err=%lu", (int)path.length, path.data, GetLastError());
        return false;
    }
    FileTimeStamp sum = 0;
    do {
        if (is_source(entry.cFileName)) {
            sum += ((FileTimeStamp)entry.ftLastWriteTime.dwHighDateTime << 32) | entry.ftLastWriteTime.dwLowDateTime;
        }
    } while (FindNextFileW(search, &entry));
    FindClose(search);
    *out = sum;
    return true;
}
```

Add `#include <wchar.h>` to `msvc.c` if it isn't there, and `#include <dirent.h>` to `posix.c`:

```c file:posix.c
// ... existing file_time ...

static bool is_source(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot != NULL && (strcmp(dot, ".c") == 0 || strcmp(dot, ".h") == 0 ||
                           strcmp(dot, ".mem") == 0 || strcmp(dot, ".inc") == 0);
}

bool directory_time(PathView path, FileTimeStamp *out, Error *err)
{
    char native[PATH_MAX];
    if (!platform_path(path, CHAR_BUFFER(native), err)) {
        return false;
    }
    DIR *search = opendir(native);
    if (search == NULL) {
        SET_ERROR(err, "directory_time: opendir(\"%.*s\") failed: %s", (int)path.length, path.data, strerror(errno));
        return false;
    }
    FileTimeStamp sum = 0;
    for (struct dirent *entry = readdir(search); entry != NULL; entry = readdir(search)) {
        char joined[PATH_MAX];
        PathView file;
        FileTimeStamp time = 0;
        PathView name = { .data = entry->d_name, .length = strlen(entry->d_name) };
        Error ignored = {0};
        /* A file deleted since readdir saw it just doesn't count. */
        if (is_source(entry->d_name) &&
            path_join(path, name, CHAR_BUFFER(joined), &file, &ignored) &&
            file_time(file, &time, &ignored)) {
            sum += time;
        }
    }
    closedir(search);
    *out = sum;
    return true;
}
```

> [!success] Green
> `Watch.DirectoryTimeChangesWhenASourceIsSaved` passes.

Two things changed on the way out of `devenv.c`. `.mem` and `.inc` files count as sources, for the schemas and templates of Lessons 13 and 14. And a directory that can't be read is now an error with a name in it, where Lesson 00 silently counted 0.

Three more tests pin down the rest. They pass at once:

```c file:memory_test/builder_test.c
// ... existing Watch.DirectoryTimeChangesWhenASourceIsSaved ...

UTEST(Watch, DirectoryTimeSeesANewSource)
{
    Error err = {0};
    Error ignored = {0};
    FileTimeStamp before = 0;
    FileTimeStamp after = 0;
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/a.c"), &err), err.message);
    /* Left by the previous run; a failure here only means there was none. */
    delete_file(S("out/watch_test/new.c"), &ignored);
    ASSERT_TRUE_MSG(directory_time(PATH_LIT("out/watch_test"), &before, &err), err.message);

    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/new.c"), &err), err.message);
    ASSERT_TRUE_MSG(directory_time(PATH_LIT("out/watch_test"), &after, &err), err.message);
    EXPECT_NE(before, after);
}

UTEST(Watch, DirectoryTimeIgnoresOtherFiles)
{
    Error err = {0};
    FileTimeStamp before = 0;
    FileTimeStamp after = 0;
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/a.c"), &err), err.message);
    ASSERT_TRUE_MSG(directory_time(PATH_LIT("out/watch_test"), &before, &err), err.message);

    sleep_ms(50);
    ASSERT_TRUE_MSG(make_empty_file(S("out/watch_test/notes.txt"), &err), err.message);
    ASSERT_TRUE_MSG(directory_time(PATH_LIT("out/watch_test"), &after, &err), err.message);
    EXPECT_EQ(before, after);
}

UTEST(Watch, DirectoryTimeNamesTheMissingDirectory)
{
    Error err = {0};
    FileTimeStamp time = 0;

    EXPECT_FALSE(directory_time(PATH_LIT("out/never_created"), &time, &err));
    EXPECT_TRUE(strstr(err.message, "out/never_created") != NULL);
}
```

Mutation checks: make `is_source` return `true`, and `DirectoryTimeIgnoresOtherFiles` goes red. Return `true` when the search can't be opened, and `DirectoryTimeNamesTheMissingDirectory` goes red. Restore both.

## 7. Split the jobs, then improve `devenv.c`

`build.exe` compiles and runs the tests. For `devenv` those are two steps with two results, so give the builder a way to stop after the first:

| Program | Command | What it does |
| --- | --- | --- |
| `build.exe` | `build` | Compiles the test program and runs it once. For when `devenv` isn't running, and for the bootstrap script. |
| `build.exe` | `build tests` | Compiles the test program and stops. Exit status 0 means `out\memory_test.exe` is freshly linked. |
| `out\devenv.exe` | (no arguments) | Watches. On a settled change it compiles the builder, runs `build tests`, and if that's green calls the test program. |

`build.exe` stays a one-shot tool, and `host.exe` (Lesson 17) never watches a source file. Only `devenv` keeps running and watching.
### 7.1 `build tests`: compile without running

`devenv` starts the builder by name, so the name goes next to `TEST_EXE` in the header:

```c file:memorymigration/memory/builder.h
// ... existing includes ...

#ifdef _WIN32
#define TEST_EXE "out\\memory_test.exe"
/* A path, not a bare name: CreateProcess searches for a bare name, and not always in this directory. */
#define BUILDER_EXE ".\\build.exe"
#else
#define TEST_EXE "out/memory_test"
/* ./ because run_process hands the line to sh, which searches PATH for a bare name. */
#define BUILDER_EXE "./build"
#endif

// ... existing declarations ...
```

Why `.\build.exe` and not `build.exe`: when the program name has no directory part, [`CreateProcessA`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessa) searches for it, starting with "the directory from which the application loaded". For `out\devenv.exe` that's `out\`, where there is no `build.exe`. The current directory comes second, but only when [`NeedCurrentDirectoryForExePath`](https://learn.microsoft.com/en-us/windows/win32/api/processenv/nf-processenv-needcurrentdirectoryforexepatha) allows it, and that depends on whether the `NoDefaultCurrentDirectoryInExePath` environment variable exists. In verification, a shell with that variable set failed with `CreateProcessA("build.exe tests") failed, err=2`. A name that contains a backslash is never searched for: it's resolved against the current directory, which is the repository root.

Now replace `build.c` entirely. `build_and_test` splits in two, and `main` learns one argument:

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

/* Compiles the test program and stops there. Returns 0 when it is freshly linked. */
int compile_tests(String compile_command)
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
    return 0;
}

/* One shot, for when devenv isn't running: compile, then run. */
int build_and_test(String compile_command)
{
    Error err = {0};
    int exit_code = 0;

    if (compile_tests(compile_command) != 0) {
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

int main(int argc, char **argv)
{
    if (!load_env()) {
        printf("build: no compiler\n");
        return 1;
    }

    Error err = {0};
    PlatformPages pages = {0};
    /* 64 KB: room for the command line many times over. */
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
    if (argc == 2 && strcmp(argv[1], "tests") == 0) {
        /* Compile only: devenv calls the test program itself. */
        return compile_tests(compile_command);
    }
    printf("usage: build [tests]\n");
    return 2;
}
```

**Checkpoint.** `build.c` changed, so run the bootstrap script. The tests run and pass as before. Then try the new argument:

```text
build.exe tests          (Windows)
./build tests            (macOS, Linux)
```

Expect the compiler's output and nothing else: no `[==========]` lines, because no test ran. The exit status is 0 (`echo %ERRORLEVEL%` or `echo $?`). `build.exe nope` prints `usage: build [tests]` and exits with 2. Both were checked on Windows with MSVC.

### 7.2 Improve `devenv.c`

Every decision in the loop now has a tested function: `directory_time` reads the disk, `should_rebuild` decides when, and `first_changed` says what. `is_source`, `directory_stamp`, `sources_stamp`, and the last `#ifdef` around OS calls go away. `step` stays. This listing uses the paths from Lesson 01 §0. Here is the whole file:

```c file:devenv.c
/* First, before any system header: posix.c defines feature-test macros. */
#ifdef _WIN32
#include "msvc.c"
#else
#include "posix.c"
#endif
#include "memory/arena.c"
#include "memory/builder.c"

#include <stdio.h>
#include <string.h>

#define POLL_MS 250
#ifdef _WIN32
#define COMPILE_BUILDER "cl /nologo /std:c11 /W4 /Zi build.c /Fe:.\\build.exe /Fo:out\\ /Fd:out\\"
#else
#define COMPILE_BUILDER "cc -std=c99 -Wall -Wextra -g -o build build.c"
#endif
/* Every source directly inside these is watched. */
static const char *const directories[] = { ".", "memory", "memory_test" };
#define DIRECTORY_COUNT (sizeof(directories) / sizeof(directories[0]))

static bool snapshot(FileTimeStamp *times, Error *err)
{
    for (size_t i = 0; i < DIRECTORY_COUNT; i += 1) {
        PathView path = { .data = directories[i], .length = strlen(directories[i]) };
        if (!directory_time(path, &times[i], err)) {
            return false;
        }
    }
    return true;
}
/* Runs one command and says whether it succeeded; the program prints its own reasons. */
static bool step(String command)
{
    Error err = {0};
    int exit_code = 0;
    if (!run_process(command, &exit_code, &err)) {
        printf("devenv: %s\n", err.message);
        return false;
    }
    return exit_code == 0;
}
static void build_and_test(void)
{
    /* Each step runs only if the one before was green. */
    if (step(S(COMPILE_BUILDER)) && step(S(BUILDER_EXE " tests")) && step(S(TEST_EXE))) {
        printf("==== PASS ====\n");
    } else {
        printf("==== FAIL ====\n");
    }
}

int main(void)
{
    FileTimeStamp built[DIRECTORY_COUNT] = {0};
    FileTimeStamp previous[DIRECTORY_COUNT] = {0};
    FileTimeStamp current[DIRECTORY_COUNT] = {0};
    Error err = {0};

    if (!load_env()) {
        printf("devenv: no compiler\n");
        return 1;
    }
    for (;;) {
        if (!snapshot(current, &err)) {
            printf("devenv: %s\n", err.message);
            return 1;
        }
        if (should_rebuild(built, previous, current, DIRECTORY_COUNT)) {
            size_t changed = first_changed(built, current, DIRECTORY_COUNT);
            printf("\n==== %s changed ====\n", directories[changed]);
            memcpy(built, current, sizeof(built));
            build_and_test();
        }
        memcpy(previous, current, sizeof(previous));
        fflush(stdout);
        sleep_ms(POLL_MS);
    }
}
```

- **One entry per directory instead of one sum.** That's what lets `first_changed` name the one that changed. `built` still starts at zeros, so the second poll still builds.
- **Three steps, in order, joined by `&&`.** A compile error never runs yesterday's test program and reports its result as today's. `devenv` adds only the `changed` line before and the `PASS` or `FAIL` line after; each program prints its own reasons.
- **No allocation.** The arrays are as long as the list, and the list is a constant.
- **`fflush(stdout)` once per poll.** When you pipe `devenv`'s output, `stdout` is fully buffered ([C99 §7.19.3 ¶7](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), and the last line would wait for the next build.

The loop has no unit test. What's left in it is glue: the checkpoint runs it for real.

## 8. Checkpoint

Stop `devenv`, run the bootstrap script, and start `out\devenv.exe` (POSIX: `out/devenv`) again. The first block says `==== . changed ====`, because every directory differs from zero and `.` is first in the list.

> [!failure] Red
> Change `ASSERT_EQ(2, 1 + 1)` to `ASSERT_EQ(3, 1 + 1)` in `bootstrap_test.c` and save:
>
> ```text
> ==== memory_test changed ====
> ...
> [  FAILED  ] Bootstrap.RunsATest
> ...
> ==== FAIL ====
> ```

> [!success] Green
> Change it back and save: `==== memory_test changed ====`, then `==== PASS ====`.

Now delete the semicolon after that assertion and save. Predict what's missing before you look. The compiler's error appears, then `build: compiling the tests failed`, then `==== FAIL ====`. There are no `[==========]` lines: the build was red, so `devenv` never called the test program. Put it back.

> [!note] What was run for this section
> On Windows with MSVC (`/W4`, no warnings): the four `DirectoryTime` tests, a compile of this `devenv.c`, and its watch functions running inside the Lesson 18 version. The mutation checks and the POSIX `directory_time` were not run.

**Common failures**

- **Visual Studio opens.** You typed `devenv` without the path. Type `out\devenv.exe`.
- **`devenv: directory_time: ... failed, err=3`, then exit.** A directory in the list doesn't exist, or `devenv` wasn't started from the repository root.
- **`LNK1104: cannot open file 'out\devenv.exe'` in the bootstrap script.** `devenv` is still running. Stop it with Ctrl+C.
- **`LNK1104: cannot open file 'out\memory_test.exe'`.** The test program is open in a debugger, and Windows won't let the linker replace a running executable. Close it, then save again.
- **Two builds for one save.** Your editor took longer than one poll between its write steps. Raise `POLL_MS` to 500.
## 9. Polling now, native notifications later

Every 250 ms the watcher lists three directories. That's a negligible cost for a few dozen files, and it works the same on every platform that has `directory_time`. Each operating system also has a push API that reports changes without polling:

- Windows: [`ReadDirectoryChangesW`](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-readdirectorychangesw)
- Linux: [`inotify`](https://man7.org/linux/man-pages/man7/inotify.7.html)
- macOS: [File System Events](https://developer.apple.com/documentation/coreservices/file_system_events)

Each of these has its own API shape, buffering, and overflow behavior, and each would need its own implementation behind `platform.h`. Polling needs nothing new, and the host starts with it too: in Lesson 18 it polls one small file to notice a new DLL. If the watched set grows into hundreds of files, or you want lower latency than one poll, put a `wait_for_change` function behind the platform boundary and keep `should_rebuild`: the settle rule still applies to the events those APIs deliver.

Timestamp resolution matters less than it seems: NTFS stores [100 ns ticks](https://learn.microsoft.com/en-us/windows/win32/sysinfo/file-times), APFS and ext4 store nanoseconds. FAT's write time has 2-second resolution, so two saves within 2 seconds on a FAT USB stick can look like one. The repository shouldn't live there anyway.

## 10. Predict, then check

With `devenv` running, save `memorymigration/memory/arena.h` without changing it (in most editors, `:w` or Ctrl+S on an unmodified buffer still writes). Predict: does `devenv` rebuild, and what does it name?

It rebuilds and names `memory`: saving rewrites the file and updates its timestamp even when the bytes are the same. The watcher compares timestamps, not contents. Comparing contents would need a hash of every file each poll. Lesson 17's builder decides what to rebuild by comparing source timestamps with output timestamps instead.

## What you proved

- `build_command` joins words into one NUL-terminated, arena-backed command line, and fails without moving the cursor when the arena is too small.
- `first_changed`, `should_rebuild`, `watch_snapshot`, and `directory_time` are public, test-driven functions. The rebuild rule waits for two polls that agree, so a multi-step save builds once.
- The compile command is data in `builder.c`.
- The builder is a one-shot tool with two commands: `build` compiles and runs the tests, `build tests` only compiles.
- `devenv` runs on tested functions, names the directory that changed, and never runs a stale test program.

What you haven't proved: the loop itself has no unit test, only the §8 run. A changed `devenv.c` still needs the bootstrap script, until Lesson 17's `build devenv`. And `devenv` only knows the test sources so far. Lesson 18 adds the engine sources as a second watch set.

**Next:** [05 · Memory init](05-memory-init-tutorial.md). Keep `devenv` running; every red and green in the rest of the roadmap appears as you save.

## Sources and further reading

- sheredom, [`utest.h`](https://github.com/sheredom/utest.h): the end of `utest_main` returns the number of failed tests, which is why `build_and_test` maps any nonzero status to `1`.
- Microsoft, [`CreateProcessA`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessa): see `lpCommandLine` for why the command line must be a NUL-terminated, writable buffer (Lesson 01's `run_process` makes the writable copy), and for the search order used when the program name has no directory part.
- Microsoft, [`NeedCurrentDirectoryForExePathA`](https://learn.microsoft.com/en-us/windows/win32/api/processenv/nf-processenv-needcurrentdirectoryforexepatha): `CreateProcess` calls it to decide whether the current directory is searched; a name containing a backslash always resolves against the current directory. This is why `BUILDER_EXE` is `.\build.exe`.
- Microsoft, [Linker Tools Error LNK1104](https://learn.microsoft.com/en-us/cpp/error-messages/tool-errors/linker-tools-error-lnk1104): the "file in use" cause is the watcher pitfall above.
- WG14, [C99 draft N1256](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf): §6.4.5 for string literal concatenation, §7.19.3 for when `stdout` is fully buffered.
- Tsoding, [nob.h](https://github.com/tsoding/nob.h): its `nob_cmd_append` builds commands from words, the same idea as `build_command`.
