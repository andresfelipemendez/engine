# 01a · Enum kinds: let the compiler check them, check the edges yourself

> [!info] What you'll accomplish
> 🏷️ **Name** every `PlatformKind` for error messages, and print `invalid` for a value that isn't one.
>
> 🚨 **Stop the build** when a `switch` misses a kind or when one enum type is assigned to another.
>
> 0️⃣ **Reserve zero for "no file"**, so a `PlatformFile` that was never opened is refused before its handle reaches the OS.
>
> 🔒 **Forget a file when you close it**, so a second close or a late write is refused instead of reaching a handle the OS may already have reused.
>
> 🗺️ **Plan** where the same checks go for the enums you'll meet in Lessons 07–14.

**Prerequisites.** [01 · Platform layer](01-platform-layer-tutorial.md) through §4.7: `create_file`, `write_file`, `close_file`, and `get_file_time` exist and their `Files.*` tests pass. §5–7 of Lesson 01 aren't needed, and [Lesson 02](02-arena-tutorial.md) doesn't depend on this one, so you can take it now or come back to it. Leave `devenv` running in the Native Tools prompt (Windows) or any terminal with `cc` (POSIX), started from the repository root.

## Where this fits

A C enum is a list of named `int` constants. The first one is 0 unless you say otherwise, and each next one adds 1 ([C99 §6.7.2.2 ¶3](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf#page=117)). A variable of the enum type is stored in some integer type the compiler picks, and it can hold any value that type can hold, not only the listed ones (¶4). So the language itself lets three mistakes through:

1. **The wrong kind.** Assigning a `RegionType` where a `TokenKind` goes compiles.
2. **A forgotten case.** A `switch` that doesn't handle a new enumerator compiles and silently falls through.
3. **A value that was never set.** Zeroed memory, a closed object, a cast, or bytes read from a file or another DLL can hold any number.

The compiler can catch the first two, but MSVC only does so if you ask for the checks. Nothing can catch the third at compile time. So the plan this lesson follows is:

- **One enum per kind**, so the compiler knows which kind each variable holds.
- **Compiler errors for mistakes inside your code** (§2).
- **Explicit checks where values arrive from outside the type system**, returning `false` with an `Error` like every other platform function (§3–§4). A check that returns an error can be tested with utest; an `assert` would abort the whole test program.

> [!note] Why not one big enum with a range per kind?
> Putting every kind in one enum (`TOKEN_START … TOKEN_END, REGION_START … REGION_END`) and asserting the range in each function does catch a token passed as a region, but only when that code runs. It also makes every kind the same type, so the compiler stops warning about mixed-up kinds. And a `switch` over regions then warns about every token, which pushes you toward `default:`, which turns off the missing-case check. Adding one token would also renumber every kind after it, and this engine keeps state across reloads. The part of that idea worth keeping is that **no valid value should be the one zeroed memory holds**. That's §3.

### The bug this lesson fixes

Today's `PlatformKind` starts at `KIND_WINDOWS`, so `KIND_WINDOWS` is 0. Every test in Lesson 01 starts with `PlatformFile file = {0};`, which zeroes every member ([C99 §6.7.8 ¶21](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf#page=139)). So a file nobody opened looks like this:

| `PlatformFile file = {0};` | What `msvc.c` sees | What `posix.c` sees |
| --- | --- | --- |
| `kind` is 0 | `KIND_WINDOWS`: "an open Windows file", so `get_file_time`'s check passes | `KIND_WINDOWS`, but `posix.c` never checks the kind |
| `native` is all zero bytes | `win_handle` is `NULL` | `posix_fd` is 0: **standard input** |

On Windows the OS refuses the `NULL` handle, so you get an error, but it describes the symptom (`GetFileTime failed, err=6`) instead of the bug (the file was never opened). On POSIX it's worse: `fstat(0)` succeeds on standard input and `get_file_time` returns `true`.

## 1. Name each kind

Error messages and test failures need to say which kind they got. Under MSVC's C compiler, utest prints only `Failure` for a failed `EXPECT_EQ` on two numbers, but it prints both strings for a failed `EXPECT_STREQ`. A name function gives you readable failures.

### 1.1 Write the test

Open `memory_test/platform_test.c` and add this test after the includes, before the first `Pages` test:

```c file:memory_test/platform_test.c
#include "utest.h"
#include "../platform.h"

#include <stdint.h>
#include <string.h>

UTEST(PlatformKind, NamesEachKind)
{
    EXPECT_STREQ("windows", platform_kind_name(KIND_WINDOWS));
    EXPECT_STREQ("posix", platform_kind_name(KIND_POSIX));
    /* 7 is no enumerator: what corrupted bytes or a bad cast would hold. */
    EXPECT_STREQ("invalid", platform_kind_name((PlatformKind)7));
}

// ... existing Pages tests ...
```

The cast `(PlatformKind)7` is legal C: the enum's integer type can represent 7, and C doesn't limit an enum variable to its listed values. It stands in for a value that came from somewhere the compiler can't see.

Open `platform.h` and add a stub directly below the `PlatformKind` enum, so the test compiles:

```c file:platform.h
typedef enum PlatformKind {
    KIND_WINDOWS,
    KIND_POSIX
} PlatformKind;

static inline const char *platform_kind_name(PlatformKind kind)
{
    (void)kind;
    return "?";
}

// ... existing FileTimeStamp, PlatformFile, and the rest ...
```

It's `static inline` because it lives in a header included by several `.c` files: each one gets its own private copy, so the linker never sees two definitions. Your `engine_string.h` already does the same with `String_equal`.

> [!failure] Red
> Save. Observed on Windows (your line numbers will differ):
>
> ```text
> memory_test\platform_test.c:12: Failure
>   Expected : "windows"
>     Actual : "?"
> memory_test\platform_test.c:13: Failure
>   Expected : "posix"
>     Actual : "?"
> memory_test\platform_test.c:15: Failure
>   Expected : "invalid"
>     Actual : "?"
> [  FAILED  ] PlatformKind.NamesEachKind
> ```

### 1.2 Make it pass with a `switch` that has no `default`

Replace the stub:

```c file:platform.h
/* For error messages and test output. No default: §2 turns a missing case into a build error. */
static inline const char *platform_kind_name(PlatformKind kind)
{
    switch (kind) {
    case KIND_WINDOWS:
        return "windows";
    case KIND_POSIX:
        return "posix";
    }
    /* Not an enumerator: a cast, or bytes that never held a PlatformKind. */
    return "invalid";
}
```

Two decisions in it:

- **No `default:`.** A `default` tells the compiler that you've handled everything else, so it stops checking whether every enumerator has a case. Without one, the compiler can list the cases you forgot (§2).
- **A `return` after the `switch`.** No `default` means a value that isn't an enumerator falls out of the `switch`. That's the `(PlatformKind)7` case, and it gets its own answer instead of a garbage pointer.

> [!success] Green
> Save. `PlatformKind.NamesEachKind` passes, along with all the earlier tests.

## 2. Make the compiler check every `switch` and every assignment

Two compiler warnings cover the mistakes inside your own code:

| Mistake | MSVC | GCC and clang |
| --- | --- | --- |
| A `switch` over an enum, with no `default`, misses an enumerator | [C4062](https://learn.microsoft.com/en-us/cpp/error-messages/compiler-warnings/compiler-warning-level-4-c4062), **off by default** | `-Wswitch`, part of [`-Wall`](https://gcc.gnu.org/onlinedocs/gcc/Warning-Options.html) |
| A value of one enum type is assigned to another enum type | C5286, on at `/W4` | `-Wenum-conversion`, part of `-Wextra` in C |

A warning scrolls past in `devenv`'s output and the tests still run. Make both errors, so a mistake stops the build. [`/we<n>`](https://learn.microsoft.com/en-us/cpp/build/reference/compiler-option-warning-level) turns warning *n* on as an error; `-Werror=<name>` does the same for GCC and clang.

Open `build.c`. In `COMPILE_TESTS`, change only the first line of each branch. Keep every source line below it:

```c file:build.c
#ifdef _WIN32
// ... existing TEST_EXE ...
#define COMPILE_TESTS                                                     \
    "cl /nologo /std:c11 /W4 /we4062 /we5286 /Zi /Od /I memory"           \
// ... existing /Fo line and source lines ...
#else
// ... existing TEST_EXE ...
#define COMPILE_TESTS                                                     \
    "cc -std=c99 -Wall -Wextra -pedantic -Werror=switch -Werror=enum-conversion -g -I memory" \
// ... existing -o line and source lines ...
#endif
```

**Checkpoint.** Save. `devenv` recompiles `build.c` before every build, so the new flags apply right away. Expect the same passing tests as before: the flags change nothing until there's a mistake.

Now break it twice to see what the flags catch.

**Mutation 1: a missing case.** In `platform_kind_name`, delete the `case KIND_POSIX:` line and its `return`. Save. Observed on Windows (your line numbers will differ):

```text
platform.h(43): error C4062: enumerator 'KIND_POSIX' in switch of enum 'PlatformKind' is not handled
platform.h(13): note: see declaration of 'PlatformKind'
```

GCC prints `error: enumeration value 'KIND_POSIX' not handled in switch [-Werror=switch]`. The error appears once for each source file that includes `platform.h`, then `FAIL`, and no test runs. Without `/we4062` this would have compiled silently on Windows. `NamesEachKind` would still have caught it, but only because a test happens to cover this one `switch`. The flag covers every `switch` over an enum, tested or not. Put the case back.

**Mutation 2: the wrong kind.** Add these two lines at the end of `NamesEachKind`:

```c file:memory_test/platform_test.c
    enum Fruit { FRUIT_APPLE };
    PlatformKind mixed_up = FRUIT_APPLE;
```

Save. Observed:

```text
memory_test\platform_test.c(18): error C5286: implicit conversion from enum type 'Fruit' to enum type 'PlatformKind'; use an explicit cast to silence this warning
```

GCC prints `error: implicit conversion from 'enum Fruit' to 'PlatformKind' [-Werror=enum-conversion]`. Delete both lines.

> [!warning] Keep the flags when the compile command changes
> [Lesson 04](04-test-watch-tutorial.md) and [Lesson 17](17-builder-tutorial.md) rewrite the test compile command as an array with one element per word. When you get there, add `"/we4062", "/we5286",` after `"/W4",`, and `"-Werror=switch", "-Werror=enum-conversion",` after `"-pedantic",`. If you don't, both mistakes go back to compiling silently.

## 3. Zero means "no file"

The table in [The bug this lesson fixes](#The%20bug%20this%20lesson%20fixes) shows the problem: 0 is a real kind. Make 0 mean "no file" instead, and refuse it at every function that takes a `PlatformFile`.

### 3.1 Write the test

Add this test to `memory_test/platform_test.c`, after the existing `Files.GetFileTimeReadsAnOpenFile`:

```c file:memory_test/platform_test.c
// ... existing Files.GetFileTimeReadsAnOpenFile ...

UTEST(Files, RefusesAFileThatWasNeverOpened)
{
    Error err = {0};
    /* Zeroed, never passed to open_file or create_file. */
    PlatformFile file = {0};
    FileTimeStamp stamp = 0;

    EXPECT_FALSE(get_file_time(&file, &stamp, &err));
    EXPECT_TRUE_MSG(strstr(err.message, "got kind none") != NULL, err.message);
}
```

The test only calls `get_file_time`, because a zeroed file's handle is harmless there: Windows refuses `NULL`, and POSIX reads standard input's time. §3.4 adds `write_file` and `close_file` once the check is in place, so the red never closes or writes to standard input.

> [!failure] Red (Windows)
> Save. Observed:
>
> ```text
> memory_test\platform_test.c:31: Failure
>   Expected : true
>     Actual : false
>    Message : GetFileTime failed, err=6
> ```
>
> `EXPECT_FALSE` passed, because Windows refused the handle. But err 6 is `ERROR_INVALID_HANDLE`: the kind check let the file through, and the OS caught it.

> [!failure] Red (POSIX)
> `EXPECT_FALSE` fails too: `fstat(0)` succeeds on standard input, so `get_file_time` returns `true`. Then the message check fails, with no `Message :` line because the message is empty. Under GCC from a C11 build (Lesson 00 §2):
>
> ```text
> memory_test/platform_test.c:30: Failure
>   Expected : false
>     Actual : true
> memory_test/platform_test.c:31: Failure
>   Expected : true
>     Actual : false
> ```

### 3.2 Give 0 its own name

Open `platform.h` and add `KIND_NONE` as the **first** enumerator, so it takes the value 0:

```c file:platform.h
typedef enum PlatformKind {
    /* 0 on purpose: a zeroed or closed PlatformFile is no file at all. */
    KIND_NONE,
    KIND_WINDOWS,
    KIND_POSIX
} PlatformKind;
```

`KIND_WINDOWS` is now 1 and `KIND_POSIX` is 2. Nothing stores these numbers: `open_file` and `create_file` assign them by name. So nothing else has to change.

**Predict before you save:** what will `devenv` print?

> [!failure] Red (a compile error this time)
> Observed:
>
> ```text
> platform.h(43): error C4062: enumerator 'KIND_NONE' in switch of enum 'PlatformKind' is not handled
> ```
>
> This is §2 at work. When you add a kind, the compiler lists every `switch` that has to handle it. In a larger engine that list is the to-do list for the change.

Add the case to `platform_kind_name`, and add `none` to the test:

```c file:platform.h
    switch (kind) {
    case KIND_NONE:
        return "none";
    case KIND_WINDOWS:
        return "windows";
    // ... existing KIND_POSIX case ...
```

```c file:memory_test/platform_test.c
UTEST(PlatformKind, NamesEachKind)
{
    EXPECT_STREQ("none", platform_kind_name(KIND_NONE));
    // ... existing expectations ...
}
```

> [!failure] Red (Windows)
> Save. It compiles, and `RefusesAFileThatWasNeverOpened` is still red, with a different message:
>
> ```text
>    Message : get_file_time: not a Windows handle
> ```
>
> Progress: the kind check refuses the file now, before Windows sees it. But the message doesn't say what it got, and only `get_file_time` checks.

### 3.3 Check the kind in one place

Each implementation file knows its own kind, so each one gets its own check. Add this function to `msvc.c` directly after the `#include` lines, so every function below it can call it. (In your current `msvc.c`, `get_file_time` comes before `native_path` and `create_file`, so "above `create_file`" isn't early enough.)

```c file:msvc.c
// ... existing #include lines ...

/* Every function that takes an open file starts here: a zeroed, closed,
   or POSIX file is refused before its handle reaches Windows. */
static bool check_open(const PlatformFile *file, const char *function, Error *err)
{
    if (file == NULL) {
        SET_ERROR(err, "%s: NULL file", function);
        return false;
    }
    if (file->kind != KIND_WINDOWS) {
        SET_ERROR(err, "%s: expected an open windows file, got kind %s", function, platform_kind_name(file->kind));
        return false;
    }
    return true;
}

// ... existing functions ...
```

And the same function in `posix.c`, also directly after the `#include` lines, where the only valid kind is `KIND_POSIX`:

```c file:posix.c
// ... existing #include lines ...

/* Every function that takes an open file starts here: a zeroed, closed,
   or Windows file is refused before its descriptor reaches the OS. */
static bool check_open(const PlatformFile *file, const char *function, Error *err)
{
    if (file == NULL) {
        SET_ERROR(err, "%s: NULL file", function);
        return false;
    }
    if (file->kind != KIND_POSIX) {
        SET_ERROR(err, "%s: expected an open posix file, got kind %s", function, platform_kind_name(file->kind));
        return false;
    }
    return true;
}
```

The function name goes into the message, so a failure says which call refused the file. Now use it. In `msvc.c`, **replace** the existing kind check at the top of `get_file_time`. In `posix.c`, **add** the check as the first lines of `get_file_time`:

```c file:msvc.c
bool get_file_time(PlatformFile *file, FileTimeStamp *out, Error *err)
{
    if (!check_open(file, "get_file_time", err)) {
        return false;
    }
    // ... existing GetFileTime call and conversion ...
}
```

```c file:posix.c
bool get_file_time(PlatformFile *file, FileTimeStamp *out, Error *err)
{
    if (!check_open(file, "get_file_time", err)) {
        return false;
    }
    // ... existing fstat call and conversion ...
}
```

> [!success] Green
> Save. Observed on Windows: `Files.RefusesAFileThatWasNeverOpened` passes, with every earlier test.

### 3.4 Check every function that takes an open file

Add the same three lines as the first lines of `read_file`, `write_file`, and `close_file`, in both `msvc.c` and `posix.c`. Change the name in the string to match each function:

```c file:msvc.c
bool write_file(PlatformFile *file, ByteView source, Error *err)
{
    if (!check_open(file, "write_file", err)) {
        return false;
    }
    // ... existing empty-view check, WriteFile call, and short-write check ...
}
```

The check goes **before** `write_file`'s empty-view early return. A zero-byte write through a file that was never opened is still a bug, and the caller should hear about it.

Now that every function checks, extend the test. A zeroed file can no longer reach `WriteFile`, `CloseHandle`, `write`, or `close`:

```c file:memory_test/platform_test.c
UTEST(Files, RefusesAFileThatWasNeverOpened)
{
    // ... existing get_file_time expectations ...

    EXPECT_FALSE(write_file(&file, BYTE_VIEW("x"), &err));
    EXPECT_TRUE_MSG(strstr(err.message, "write_file: expected an open") != NULL, err.message);
    EXPECT_FALSE(close_file(&file, &err));
    EXPECT_TRUE_MSG(strstr(err.message, "close_file: expected an open") != NULL, err.message);
}
```

Each message check names the function, so a check pasted into the wrong function with the wrong name fails too.

> [!success] Green
> Save. It passes at once (observed on Windows).

**Mutation check (Windows):** delete the `check_open` lines from `write_file` and save. Observed: `Message : write_file: WriteFile failed, err=6`. The OS caught it, not your check. Put the lines back.

**Your turn:** add a `read_file` expectation to the same test. It needs a destination, so declare `unsigned char bytes[4];` and a `ByteView got = {0};`, call `read_file(&file, BYTE_BUFFER(bytes), &got, &err)`, and check for `read_file: expected an open`. Predict before you save: should `got.length` change when the call is refused? It shouldn't: the check returns before `*result` is written.

## 4. Closing forgets the file

A closed `PlatformFile` still holds its old kind and its old handle number. Using it again is worse than using a zeroed one, because the number may now belong to another file:

- **POSIX** gives each new descriptor [the lowest number not currently open](https://pubs.opengroup.org/onlinepubs/9799919799/functions/V2_chap02.html) (§2.6, "File Descriptor Allocation"). Close fd 5, open another file, and the new file is almost certainly fd 5. A late `write_file` through the stale `PlatformFile` writes into the wrong file, and it succeeds.
- **Windows** reuses handle values too. And [`CloseHandle`](https://learn.microsoft.com/en-us/windows/win32/api/handleapi/nf-handleapi-closehandle) on an invalid handle raises an exception if the program is running under a debugger, which is how you'll run the host from Lesson 19 on. The docs name closing a handle twice as one way that happens.

So `close_file` should set the kind back to `KIND_NONE`. Then §3's check refuses every later use, and the old handle number is never read again.

### 4.1 Write the test

```c file:memory_test/platform_test.c
// ... existing Files.RefusesAFileThatWasNeverOpened ...

UTEST(Files, CloseForgetsTheFile)
{
    Error err = {0};
    PlatformFile file = {0};
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(create_file(PATH_VIEW(TEST_DIR "/closed.txt"), &file, &err), err.message);
    ASSERT_TRUE_MSG(close_file(&file, &err), err.message);

    /* ASSERT, not EXPECT: if close kept the handle, stop before anything uses it again. */
    ASSERT_STREQ("none", platform_kind_name(file.kind));
}
```

`ASSERT_STREQ` returns from the test when it fails. §4.3 adds a second `close_file` call below it, and that call must never run with a stale handle, not even in the red.

> [!failure] Red
> Save. Observed:
>
> ```text
> memory_test\platform_test.c:51: Failure
>   Expected : "none"
>     Actual : "windows"
> [  FAILED  ] Files.CloseForgetsTheFile
> ```
>
> On POSIX the actual is `"posix"`.

### 4.2 Reset the file before closing it

Replace `close_file` in both files:

```c file:msvc.c
bool close_file(PlatformFile *file, Error *err)
{
    if (!check_open(file, "close_file", err)) {
        return false;
    }
    /* Forget the handle first: even if CloseHandle fails, it's no longer ours to use. */
    HANDLE handle = file->native.win_handle;
    *file = (PlatformFile){ .kind = KIND_NONE };
    if (!CloseHandle(handle)) {
        SET_ERROR(err, "close_file: CloseHandle failed, err=%lu", GetLastError());
        return false;
    }
    return true;
}
```

```c file:posix.c
bool close_file(PlatformFile *file, Error *err)
{
    if (!check_open(file, "close_file", err)) {
        return false;
    }
    /* Forget the descriptor first: even a failed close must not be retried. */
    int fd = file->native.posix_fd;
    *file = (PlatformFile){ .kind = KIND_NONE };
    if (close(fd) != 0) {
        SET_ERROR(err, "close_file: close failed: %s", strerror(errno));
        return false;
    }
    return true;
}
```

The reset comes **before** the OS call, so it happens even when the close fails. That's deliberate. On Linux, `close` releases the descriptor even when it reports an error, and [retrying it is "the wrong thing to do"](https://man7.org/linux/man-pages/man2/close.2.html): by then the number may belong to another file. A failed `CloseHandle` means the handle was already invalid. Either way, the caller has nothing left it could safely retry.

`(PlatformFile){ .kind = KIND_NONE }` is a compound literal with a designated initializer: every member it doesn't name is zeroed, so the union is cleared too.

> [!success] Green
> Save. Observed on Windows: `Files.CloseForgetsTheFile` passes.

### 4.3 Prove a closed file is refused

Add these lines at the end of `CloseForgetsTheFile`:

```c file:memory_test/platform_test.c
    // ... existing ASSERT_STREQ ...

    EXPECT_FALSE(close_file(&file, &err));
    EXPECT_TRUE_MSG(strstr(err.message, "got kind none") != NULL, err.message);
    EXPECT_FALSE(write_file(&file, BYTE_VIEW("x"), &err));
```

> [!success] Green
> Save. It passes at once (observed on Windows): §3's check refuses the closed file just as it refused the zeroed one.

**Mutation check:** comment out the `*file = (PlatformFile){ .kind = KIND_NONE };` line in `close_file` and save. `ASSERT_STREQ` fails with `Actual : "windows"`, and the test stops there, so the second `close_file` never reaches `CloseHandle`. Put the line back.

## 5. Where values arrive as numbers: the plan for later lessons

`PlatformKind` gets its values from your own functions, so §3–4 only had to handle "never set" and "no longer valid". Later enums also arrive as **numbers**: read from a file, from another DLL's tables, or used as an array index. This section is a plan, not a checkpoint. Apply it when you reach each lesson.

**The range check for an enum-typed value**, for any enum that ends in a `_COUNT` member:

```c
/* (unsigned) makes a negative value huge, so one comparison rejects both ends. */
static inline bool region_type_valid(RegionType region)
{
    return ((unsigned)region < (unsigned)REGION_COUNT);
}
```

Use it where a value could hold anything, and refuse the value with an `Error` there. Inside one module, where a value only ever comes from your own enumerators, let the compiler check it instead.

| Enum | Lesson | Where values come from | Check |
| --- | --- | --- | --- |
| `RegionType` | [08](08-memory-index-tutorial.md) | Your own constants, used as indexes into `regions[REGION_COUNT]` | Compiler only, while every index is a named enumerator. Add `region_type_valid` the first time an index is computed or read from memory. |
| `TokenKind` | [12](12-lexer-tutorial.md) | Only the lexer creates tokens | Compiler only. Every `switch` over `TokenKind` without `default:` is checked by `/we4062`. |
| `SchemaType` | [13](13-c-codegen-tutorial.md) | Text: `parse_field` turns the spelling `i32` into `SCHEMA_I32` | `parse_field` already returns `false` for an unknown spelling, which is the conversion check. The `schema_types[]` table indexed by `SchemaType` isn't covered by `/we4062`: Lesson 13 adds `SCHEMA_STRUCT`, which has no row. Look it up through a `switch` without `default:`, and the compiler finds the missing row for you. |
| Storage kind (`STORAGE_I32`, `STORAGE_U32`) | [13](13-c-codegen-tutorial.md), [14](14-dll-migration-tutorial.md) | A `uint32_t` field in a layout table exported by **another DLL** | `valid_layout` refuses any kind it doesn't know. Keep the field `uint32_t`, not the enum type: an enum's size is the compiler's choice (¶4), and these tables cross a DLL boundary. Keep the kinds starting at 1, as your `engine_api.h` already does, so a zeroed row is never a valid field: the same rule as §3's `KIND_NONE`. |

## Predict, then check

1. Add `KIND_TEST` between `KIND_NONE` and `KIND_WINDOWS`. Predict which lines fail to build, then save. (Only `platform_kind_name`: `check_open` compares with `!=`, which has no list of cases to check.) Remove it.
2. `PlatformLibrary` has a `kind` too, and a zeroed one is now `KIND_NONE`. When [Lesson 14](14-dll-migration-tutorial.md) adds `unload_library`, what should it do first, and what should it do to the struct before calling `FreeLibrary`? (The same as `close_file`: check the kind, then reset it to `KIND_NONE` before the OS call.)

## What you proved

- `platform_kind_name` names every kind and returns `invalid` for a value outside the enum.
- A `switch` that misses an enumerator, and an assignment from another enum type, stop the build on MSVC and GCC.
- A zeroed `PlatformFile` and a closed one are refused by every function that takes an open file, with a message naming the function and the kind it got. Neither reaches the OS.

What you haven't proved: anything on POSIX, until you build there (the POSIX reds above are expected, not observed); that a stale descriptor really gets reused (the test refuses it before that can matter); or the checks in §5, which belong to later lessons. **Next:** [02 · Arena](02-arena-tutorial.md), or back to wherever you left off in Lesson 01.

> [!note] Verification
> The Windows reds, greens, and compile errors above were observed with MSVC (Visual Studio 18, `/std:c11 /W4 /we4062 /we5286`) in a scratch copy of these snippets, using Lesson 01's Windows file functions and the repository's `utest.h`. The GCC errors were observed with MinGW gcc 15.1 (`-std=c99 -Wall -Wextra -pedantic -Werror=switch -Werror=enum-conversion`). On Linux (Ubuntu under WSL, gcc 13, `-std=c11` so the values print), the two POSIX reds above were run as written and printed what they show, and the finished lesson's 36 tests pass. To run them yourself, see [Run the tests on Linux](run-tests-on-linux.md). Not run: macOS.

## Sources and further reading

- WG14, [C99 committee draft N1256](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf). §6.7.2.2 ¶3 says enumeration constants are `int` and that counting starts at 0; ¶4 leaves the enum's integer type to the compiler. §6.7.8 ¶21 is why `{0}` and `(PlatformFile){ .kind = KIND_NONE }` zero every member they don't name.
- Microsoft, [Compiler warning C4062](https://learn.microsoft.com/en-us/cpp/error-messages/compiler-warnings/compiler-warning-level-4-c4062). Note the condition: it fires only when there's no `default` label, and it's off by default. [Warning level options](https://learn.microsoft.com/en-us/cpp/build/reference/compiler-option-warning-level) documents `/we`.
- GCC, [Warning options](https://gcc.gnu.org/onlinedocs/gcc/Warning-Options.html). Look up `-Wswitch` and `-Wswitch-enum`, the stricter variant that also checks a `switch` with a `default`, and `-Wenum-conversion`.
- Microsoft, [`CloseHandle`](https://learn.microsoft.com/en-us/windows/win32/api/handleapi/nf-handleapi-closehandle). Read the Remarks on invalid handles under a debugger.
- The Open Group, [POSIX General Information, §2.6 File Descriptor Allocation](https://pubs.opengroup.org/onlinepubs/9799919799/functions/V2_chap02.html), and the Linux [`close(2)`](https://man7.org/linux/man-pages/man2/close.2.html) man page, section "Dealing with error returns from close()".
