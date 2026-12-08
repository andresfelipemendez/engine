# 00 · Bootstrap: save a file, see the tests run

> [!info] What you'll accomplish
> 🧹 **Remove** the Visual Studio projects and Google Test, so nothing but C source and a C compiler builds this engine.
>
> 📦 **Vendor** one header, `utest.h`, and write your first C99 test.
>
> 🔨 **Write** `build.c`, a tiny C program that compiles the tests and runs them. You never start it yourself: `devenv` compiles it and runs it.
>
> 🔴 **See a red**: a failing test prints its file and line, and `devenv` prints `FAIL`. Then turn it green.
>
> 👀 **Start `devenv`**, the one program you run: the smallest version of your development environment. Save a file, and the tests recompile and run about a second later.
>
> ⚡ **Skip `vcvars64.bat`**: `devenv` loads saved compiler paths in milliseconds, from any terminal, and only runs the slow script when they stop working.

**Prerequisites.** On Windows, open the **x64 Native Tools Command Prompt for VS** (there's a shortcut in the repository root) so `cl` is on `PATH`. On macOS or Linux, any terminal with `cc` (clang or GCC). Run every command in this lesson from the repository root.

## Where this fits

The engine's end goal is a running host that swaps in a new build of the engine DLL and migrates live memory from the old build's layout to the new one's. The host never builds anything: it only notices that a new DLL has appeared. Building is a separate job with its own two programs, and you write both in this lesson. You only ever start one of them, `devenv.exe`. `build.exe` runs the compiler. `devenv.exe` is your development environment: here it runs `build.exe` every time you save. It gets better as you go, one small step at a time (§9 lists the steps); by [Lesson 19](19-devenv-tutorial.md) it also opens your text editor, starts the host, and attaches the debugger to it. The [roadmap](README.md#Four%20programs) shows all four programs side by side.

This lesson uses the builder for the job you need first: compiling and running tests. That order isn't a detour. The tests are where the host's behavior gets written down: from Lesson 14 on, they load DLLs and migrate memory through the same functions the host, `engine.exe`, will call.

Until now, tests ran in Visual Studio's Test Explorer through Google Test, which is C++. That meant `extern "C"` blocks in every header, C++20 test files, a NuGet package, and a project file per library. Replacing all of it with one C program has three effects you'll rely on later:

- **Tests are C99**, like the engine. Library headers no longer need `#ifdef __cplusplus` guards.
- **The same builder runs on Windows and POSIX.** Lesson 01 adds `posix.c` next to `msvc.c`, and the same tests run against both.
- **`devenv` runs this builder on every save.** From this lesson on, a save recompiles and reruns the tests. In Lesson 18 a save to an engine source builds a new DLL, and the running host picks it up on its own.

The approach follows Tsoding's [nob.h](https://github.com/tsoding/nob.h) ("no build"): the build script is a C program, built by the same compiler it drives. nob rebuilds itself when its own source changes; here `devenv` does that job, by compiling `build.c` before every build.

## 1. Remove the Visual Studio projects

The `.c` and `.h` files stay. Only the project files and the Google Test package go. Run from the repository root:

```bat
git rm memory/memory.vcxproj memory/memory.vcxproj.filters
git rm memory_test/memory_test.vcxproj memory_test/packages.config memory_test/pch.h memory_test/pch.cpp
```

Skip any file `git rm` says doesn't match: it's already gone. Delete the untracked NuGet `packages\` folder too, any `*.vcxproj.user` files, and any `.vs\`, `x64\`, or `Debug\` folders Visual Studio left behind. The library lives in `memory/` and its tests and fixtures in `memory_test/`, both beside `build.c` at the repository root; every lesson uses those paths.

Your Google Test files, `test.cpp`, `arena_test.cpp`, and `lexer_test.cpp`, stay on disk for now. The builder compiles an explicit list of files, so it simply won't see them. Lesson 02 ports the arena tests, Lesson 05 onward ports `test.cpp`, and Lesson 12 ports the lexer tests, each one as you revisit it.

## 2. Vendor `utest.h`

[`utest.h`](https://github.com/sheredom/utest.h) is a single public-domain header by Neil Henning. It registers each test before `main` runs and prints output in the same shape as Google Test, so the `[ RUN ]` and `[  FAILED  ]` lines will look familiar. Download the exact version these lessons were checked against:

```bat
curl -L -o memory_test/utest.h https://raw.githubusercontent.com/sheredom/utest.h/fc4715da3b3e3bfa936cf69850f2cfe969ed85b7/utest.h
```

`curl` ships with Windows 10 and later. Commit `utest.h` with the rest of the source: a vendored header pinned to a known version means everyone builds the same test runner.

Two things to know before you write a test:

- **Assertions.** `ASSERT_EQ(expected, actual)` stops the test on failure; `EXPECT_EQ` records the failure and keeps going. The same pairs exist for `TRUE`, `FALSE`, `NE`, `LT`, `LE`, `GT`, `GE`, and `STREQ`. There's no `<<` message streaming as in Google Test; use the `_MSG` variants instead, for example `EXPECT_TRUE_MSG(ok, "parser rejected a valid field")`.
- **Failure output differs by compiler and standard.** A failed `EXPECT_EQ(4, 5)` prints both values (`Expected : (4) == (5)`, `Actual : 4 vs 5`) only under clang or GCC compiling C11 or later, because `utest.h` picks a printer for each value with C11's `_Generic`. This project compiles its tests as C99 (`-std=c99`), so clang and GCC print `Actual : undef vs undef`. MSVC prints only the file, the line, and `Failure (Expected == Actual)`, because `utest.h` has a value-printing version of its comparison macros only for clang and GCC. So in your builds the line number tells you which check failed, and the values don't appear. Later lessons often quote them anyway, marked "clang:", from a C11 build, because they say what the variables held. When a value matters for diagnosis, add a `_MSG` or print it. To see the values for one run on POSIX, change `-std=c99` to `-std=c11` in `COMPILE_TESTS`, save, and change it back.

## 3. Write a test that must fail

A test runner that never reports failure is worse than none. So the first test is wrong on purpose: it checks that the whole chain, from assertion to process exit status, reports a red.

Create `test_main.c`. It's the only file allowed to define `main` and utest's global state. Lesson 03 adds the shared test arena here.

```c file:memory_test/test_main.c
#include "utest.h"

/* Defines utest's global state and a main() that runs every registered test. */
UTEST_MAIN()
```

Create the first test file:

```c file:memory_test/bootstrap_test.c
#include "utest.h"

UTEST(Bootstrap, ReportsAFailure)
{
    /* Deliberately wrong: proves a failure reaches the exit status. */
    ASSERT_EQ(3, 1 + 1);
}
```

Every test file includes `utest.h` and registers its tests with `UTEST(Set, Name)`. The set and name become `Bootstrap.ReportsAFailure`, which is also how you'll filter tests later.

## 4. Write the builder

The builder needs to do two things: compile the test program, then run it and return its status. Create `build.c` at the repository root:

```c file:build.c
#include <stdio.h>
#include <stdlib.h>

/* Every output goes under out/, which .gitignore already ignores. */
#ifdef _WIN32
#define TEST_EXE "out\\memory_test.exe"
#define COMPILE_TESTS                                                     \
    "cl /nologo /std:c11 /W4 /Zi /Od /I memory"                           \
    " /Fo:out\\ /Fd:out\\ /Fe:" TEST_EXE                                  \
    " memory_test\\test_main.c"                                           \
    " memory_test\\bootstrap_test.c"
#else
#define TEST_EXE "out/memory_test"
#define COMPILE_TESTS                                                     \
    "cc -std=c99 -Wall -Wextra -pedantic -g -I memory"                   \
    " -o " TEST_EXE                                                       \
    " memory_test/test_main.c"                                            \
    " memory_test/bootstrap_test.c"
#endif

int main(void)
{
    /* shortcut: system() runs each command through the shell; Lesson 01 replaces it with run_process. */
    if (system(COMPILE_TESTS) != 0) {
        printf("build: compiling the tests failed\n");
        return 1;
    }

    /* Any nonzero status means at least one test failed. */
    if (system(TEST_EXE) != 0) {
        return 1;
    }
    return 0;
}
```

Notice three decisions:

- **The file list is explicit.** No `*.c` globbing. When a lesson adds a source file, you add one line here, and the build never picks up a stray file such as the old `test.cpp`.
- **`/std:c11` on MSVC.** MSVC has no C99 switch; [`/std:c11`](https://learn.microsoft.com/en-us/cpp/build/reference/std-specify-language-standard-version) is the closest standard mode, and everything in these lessons is valid C99. When a lesson uses a C11-only feature, it says so.
- **`/Zi` and `-g` keep debug information**, so you can debug without an IDE (see §6).

The `system()` call is a temporary shortcut and is marked as one. It hands a whole string to the shell, and on POSIX it returns an encoded wait status rather than the exit code. Lesson 01 replaces it with `run_process` from the platform layer, which you'll test like any other function.

## 5. The bootstrap script: the only compiler command you type

Two programs need compiling before anything runs on its own. `devenv` (§7) compiles `build.c` before every build, so `build.c` takes care of itself. `devenv.c` is the one file nothing else can compile the first time. Put that one command in a script:

```bat file:build.bat
@echo off
if not exist out mkdir out
cl /nologo /std:c11 /W4 /Zi devenv.c /Fe:devenv.exe /Fo:out\ /Fd:out\ || exit /b 1
```

```sh file:build.sh
#!/bin/sh
set -e
mkdir -p out
cc -std=c99 -Wall -Wextra -g -o devenv devenv.c
```

On POSIX, make the script executable once (`chmod +x build.sh`), and add a line `/devenv` to `.gitignore`. The `.gitignore` already ignores `build`, `*.exe`, and `out`.

| When | What you run |
| --- | --- |
| A fresh clone, or you changed `devenv.c` | the bootstrap script, with `devenv` stopped |
| Starting work | `.\devenv.exe` (POSIX: `./devenv`), once |
| Everything else | nothing: save a file |

The repository root already has an older `build.bat` and `build.c` ("Hello from build!"). Replace both entirely. Don't run the script yet: the `devenv.c` on disk is an old prototype, and §7 rewrites it. If you have an empty `host.c`, leave it; Lesson 17 fills it in.

**The first red is waiting.** `bootstrap_test.c` expects `1 + 1` to be `3`. You'll see it fail in §7, through the program you'll use from then on.

## 6. Debug without Visual Studio

Once §7 has built the test program, `/Zi` has written `out\memory_test.pdb`. Open the program in the RAD Debugger that's already in the repository root:

```bat
raddbg out\memory_test.exe --filter=Bootstrap.*
```

On POSIX, use `lldb out/memory_test -- '--filter=Bootstrap.*'` or `gdb --args out/memory_test '--filter=Bootstrap.*'`. Quote the filter: zsh, the default macOS shell, otherwise tries to expand `*` as a file pattern and stops with `no matches found`. The `--filter` argument goes to utest, so you can debug one test at a time. `out\memory_test.exe --list-tests` prints every registered name.

## 7. `devenv`: save a file, see the tests run

`devenv` is the program you start, and the only one. In this lesson it does one thing: when a source file changes, it compiles and runs the builder. That compiles and runs the tests.

It needs to answer one question, "did anything change?", and the cheapest answer is one number. Add up the last-write times of every `.c` and `.h` file in a few directories. A save, a new file, or a deleted file changes the sum.

The loop keeps two numbers: `built`, the sum the last build saw, and `previous`, the sum from the last poll. **Build when the sum differs from `built` and equals `previous`**: something changed, and it has stopped changing. Without the second half, `devenv` could compile a file your editor has only half written.

The repository root has an older `devenv.c`, a prototype that runs `cl` and opens `devenvlib.dll`. Replace it entirely. It uses only the C library and a few OS calls, on purpose: you're about to spend a lesson rewriting `platform.h` and `msvc.c`, and the tool that runs your tests shouldn't break with them.

```c file:devenv.c
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define POLL_MS 250

/* ---- what each OS does differently ---- */

static bool is_source(const char *name)
{
    size_t length = strlen(name);
    return length > 2 && (strcmp(name + length - 2, ".c") == 0 || strcmp(name + length - 2, ".h") == 0);
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define COMPILE_BUILDER "cl /nologo /std:c11 /W4 /Zi build.c /Fe:.\\build.exe /Fo:out\\ /Fd:out\\"
#define RUN_BUILDER ".\\build.exe"

static void sleep_ms(unsigned milliseconds)
{
    Sleep(milliseconds);
}

/* Every output goes under out/. Failing because it already exists is fine. */
static void make_out_directory(void)
{
    CreateDirectoryA("out", NULL);
}

/* Adds up the write times of a directory's sources. Any save, new file, or deletion changes the sum. */
static uint64_t directory_stamp(const char *directory)
{
    char pattern[MAX_PATH];
    uint64_t sum = 0;
    WIN32_FIND_DATAA entry;
    snprintf(pattern, sizeof(pattern), "%s\\*", directory);
    HANDLE search = FindFirstFileA(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        return 0;
    }
    do {
        if (is_source(entry.cFileName)) {
            sum += ((uint64_t)entry.ftLastWriteTime.dwHighDateTime << 32) | entry.ftLastWriteTime.dwLowDateTime;
        }
    } while (FindNextFileA(search, &entry));
    FindClose(search);
    return sum;
}

#else
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>

#define COMPILE_BUILDER "cc -std=c99 -Wall -Wextra -g -o build build.c"
#define RUN_BUILDER "./build"

static void sleep_ms(unsigned milliseconds)
{
    struct timespec time = { .tv_sec = milliseconds / 1000, .tv_nsec = (long)(milliseconds % 1000) * 1000000 };
    nanosleep(&time, NULL);
}

static void make_out_directory(void)
{
    mkdir("out", 0755);
}

static uint64_t directory_stamp(const char *directory)
{
    uint64_t sum = 0;
    DIR *search = opendir(directory);
    if (search == NULL) {
        return 0;
    }
    for (struct dirent *entry = readdir(search); entry != NULL; entry = readdir(search)) {
        char path[1024];
        struct stat info;
        snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
        if (is_source(entry->d_name) && stat(path, &info) == 0) {
            /* st_mtime counts whole seconds; the size tells most quick second saves apart. */
            sum += ((uint64_t)info.st_mtime * 1000003u) + (uint64_t)info.st_size;
        }
    }
    closedir(search);
    return sum;
}
#endif

/* ---- the program ---- */

/* Every .c and .h directly inside these is watched. */
static const char *const directories[] = { ".", "memory", "memory_test" };

static uint64_t sources_stamp(void)
{
    uint64_t sum = 0;
    for (size_t i = 0; i < sizeof(directories) / sizeof(directories[0]); i += 1) {
        sum += directory_stamp(directories[i]);
    }
    return sum;
}

static void build_and_test(void)
{
    printf("\n==== build ====\n");
    fflush(stdout);
    /* build.c is compiled too, so a test file you just added to its list is picked up. */
    if (system(COMPILE_BUILDER) == 0 && system(RUN_BUILDER) == 0) {
        printf("==== PASS ====\n");
    } else {
        printf("==== FAIL ====\n");
    }
    fflush(stdout);
}

int main(void)
{
    make_out_directory();
    /* 0 is no build yet, so the first settled poll builds. */
    uint64_t built = 0;
    uint64_t previous = 0;
    for (;;) {
        uint64_t current = sources_stamp();
        /* Changed since the last build, and not still changing. */
        if (current != built && current == previous) {
            built = current;
            build_and_test();
        }
        previous = current;
        sleep_ms(POLL_MS);
    }
}
```

What to notice:

- **`built` starts at 0**, which no real sum equals, so the second poll always builds. There's no separate "first build" code.
- **`built = current` happens before the build.** If you save again while the compiler runs, the next poll sees a new sum and builds again. And a red build doesn't retry itself: it waits for your next save.
- **`build.c` is compiled on every save.** It costs a fraction of a second. In return, a test file you add to `COMPILE_TESTS` is compiled and run on that same save, with nothing to restart.
- **There is no list of files**, only directories. A new test file is watched the moment it exists.
- **`out/` isn't watched.** The build writes there, and a watched output would trigger builds forever.
- **`".\\build.exe"`, not `"build.exe"`.** That C string is the command `.\build.exe`. Windows doesn't always search the current directory for a bare name.

`directories` lists the repository root and the two source folders beside it: `memory/` for the library and `memory_test/` for the tests and fixtures. A directory that doesn't exist adds nothing to the sum.

Now run §5's bootstrap script (`build.bat` or `./build.sh`), in the Native Tools prompt on Windows. Expect one line, `devenv.c`, and no warnings.

> [!warning] Check one line of `build.c` first
> If yours says `if(!system(TEST_EXE)!=0)`, the `!` is extra: it turns a passing run into exit status 1, so `devenv` would print FAIL over green tests. Make it `if (system(TEST_EXE) != 0)`.

Then start `devenv` by its path, in its own terminal, still in the Native Tools prompt:

```text
.\devenv.exe             (Windows)
./devenv                 (macOS, Linux)
```

Always type the `.\` on Windows: in that prompt, plain `devenv` can mean Visual Studio. Leave it running. You don't call `build.exe` or the test program yourself; a save does.

> [!failure] Red
> Don't save anything yet. The first poll builds, and the test from §3 fails:
>
> ```text
> ==== build ====
> build.c
> test_main.c
> bootstrap_test.c
> ...
> [ RUN      ] Bootstrap.ReportsAFailure
> memory_test\bootstrap_test.c:6: Failure (Expected == Actual)
> [  FAILED  ] Bootstrap.ReportsAFailure (…ns)
> ...
> ==== FAIL ====
> ```
>
> Under clang or GCC with `-std=c99`, the failure line also shows `Expected : (3) == (1 + 1)` and `Actual : undef vs undef`; with `-std=c11` it shows `Actual : 3 vs 2`.

This red proves the important part: the assertion failed, the test program exited 1, the builder passed that status on, and `devenv` reported it.

> [!success] Green
> Change the expectation in `bootstrap_test.c` to `ASSERT_EQ(2, 1 + 1);`, rename the test to `Bootstrap.RunsATest`, and save. Don't touch the terminal. About a second later: `[  PASSED  ] 1 tests.` and `==== PASS ====`.

Delete the semicolon after the assertion and save. Predict: does a test run? (No. The compiler's error appears and then `FAIL`. `build` never reaches the test program, so you can't mistake yesterday's result for today's.) Put it back. Ctrl+C stops `devenv`.

**Common failures**

- **Nothing prints at all.** `devenv` found no sources, so its sum is 0, which equals `built`. Either it wasn't started from the repository root, or `directory_stamp` searches for the directory itself: the pattern must be `"%s\\*"`, with the `\\*`, so that `FindFirstFileA` lists what's inside.
- `'cl' is not recognized`: you're in a plain terminal. Open the x64 Native Tools Command Prompt and `cd` to the repository root. §8 removes this step.
- `warning C4013: 'system' undefined`: `devenv.c` is missing `#include <stdlib.h>`.
- `Cannot open include file: 'utest.h'`: the download in §2 failed or saved somewhere else. Check `memory_test\utest.h` exists and starts with a comment, not an HTML error page.
- `LNK1104: cannot open file 'out\memory_test.exe'`: a previous run is still open, often in a debugger. Close it and save again.
- `multiple definition of 'utest_state'` or of `main`: `UTEST_MAIN()` appears in more than one file. Keep it only in `test_main.c`.

## 8. From any terminal, without waiting for `vcvars64.bat`

On Windows, `devenv` only works in the Native Tools prompt, because that prompt ran `vcvars64.bat`. Running it takes over a second on every start. But what it does is simple: it sets `PATH`, `INCLUDE`, and `LIB` to directories that only change when Visual Studio or the Windows SDK changes. So save its result and reuse it:

1. If the compiler already works, do nothing.
2. Otherwise load the saved paths. If the compiler works now, done. This is what happens nearly every time.
3. Otherwise run `vcvars64.bat` once, save what it set, and load that.

Step 3 is what a hardcoded copy can't do. The old `load_env` in `msvc.c` hardcodes `MSVC\14.51.36231`. Compare that with what's installed:

```bat
dir "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC"
```

On the machine this was written on, that version is gone: an update replaced it.

"Works" has to mean more than "`cl` exists", or a removed SDK would go unnoticed until the first `#include <stdio.h>`. `compiler_works` looks for one file from each place a build needs, with [`_searchenv_s`](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/searchenv-s-wsearchenv-s), which searches the directories in an environment variable. It starts no process, so it's fast.

Add this to the `_WIN32` half of `devenv.c`, after `directory_stamp`. Correct `VCVARS` if your Visual Studio is elsewhere:

```c file:devenv.c
/* The compiler paths, saved by the last run of vcvars64.bat. */
#define ENV_FILE "out\\vcvars.env"
/* Change this one line when you move to another Visual Studio. */
#define VCVARS "C:\\Program Files\\Microsoft Visual Studio\\18\\Community\\VC\\Auxiliary\\Build\\vcvars64.bat"
/* Three rows, in this order: PATH, INCLUDE, LIB. PATH ends in ; so the old PATH can follow it.
   Starts from an almost empty environment, so only what vcvars64.bat adds is saved.
   /v:on turns on !NAME!, which is read when the command runs; %NAME% would be read before vcvars64.bat. */
#define DUMP_VCVARS \
    "cmd /v:on /c \"set INCLUDE=& set LIB=& set LIBPATH=& set \"PATH=%SystemRoot%\\System32;%SystemRoot%\"" \
    "& call \"" VCVARS "\" >nul 2>nul && (echo !PATH!;& echo !INCLUDE!& echo !LIB!) > " ENV_FILE "\""

static bool found(const char *file, const char *variable)
{
    char path[MAX_PATH] = "";
    return _searchenv_s(file, variable, path, sizeof(path)) == 0 && path[0] != '\0';
}

/* One file from each place a build needs: the compiler, the CRT, and the Windows SDK. */
static bool compiler_works(void)
{
    return found("cl.exe", "PATH") && found("link.exe", "PATH")
        && found("vcruntime.h", "INCLUDE") && found("stdio.h", "INCLUDE") && found("windows.h", "INCLUDE")
        && found("vcruntime.lib", "LIB") && found("ucrt.lib", "LIB") && found("kernel32.lib", "LIB");
}

/* Three rows, in DUMP_VCVARS's order. False if one is missing or couldn't be set. */
static bool apply_env_file(void)
{
    static char path[_MAX_ENV];
    static char include[_MAX_ENV];
    static char lib[_MAX_ENV];
    FILE *file = fopen(ENV_FILE, "r");
    if (file == NULL) {
        return false;
    }
    bool complete = fgets(path, sizeof(path), file) != NULL
        && fgets(include, sizeof(include), file) != NULL
        && fgets(lib, sizeof(lib), file) != NULL;
    fclose(file);
    if (!complete) {
        return false;
    }

    /* fgets keeps the newline; strcspn finds it. */
    include[strcspn(include, "\r\n")] = '\0';
    lib[strcspn(lib, "\r\n")] = '\0';

    /* Your own PATH goes after the compiler's, starting on top of the newline. */
    const char *old = getenv("PATH");
    if (old == NULL) {
        old = "";
    }
    size_t length = strcspn(path, "\r\n");
    if (length + strlen(old) >= sizeof(path)) {
        printf("devenv: PATH would be longer than Windows allows\n");
        return false;
    }
    strcpy(path + length, old);

    return _putenv_s("PATH", path) == 0
        && _putenv_s("INCLUDE", include) == 0
        && _putenv_s("LIB", lib) == 0;
}

static bool load_env(void)
{
    if (compiler_works()) {
        return true;
    }
    if (apply_env_file() && compiler_works()) {
        return true;
    }
    printf("devenv: saved compiler paths don't work, running vcvars64.bat once\n");
    fflush(stdout);
    CreateDirectoryA("out", NULL);
    return system(DUMP_VCVARS) == 0 && apply_env_file() && compiler_works();
}
```

In the POSIX half, `cc` is always on `PATH`:

```c file:devenv.c
static bool load_env(void)
{
    return true;
}
```

And call it first in `main`:

```c file:devenv.c
int main(void)
{
    make_out_directory();
    if (!load_env()) {
        printf("devenv: no compiler\n");
        return 1;
    }
    // ... existing built, previous, and loop ...
```

- **The file holds three rows of plain values**, with no names, so loading needs no parsing. The order in `DUMP_VCVARS` and the order of the three `fgets` calls must match.
- **`PATH` is prepended, `INCLUDE` and `LIB` are replaced.** Your other tools need the rest of your `PATH`. The other two are normally set only by `vcvars64.bat`, so there's nothing to keep.
- **Only three variables are saved**, not everything `set` prints: your environment can hold passwords and tokens, and those don't belong in a file. `out/` is ignored by git, so the file stays on your machine.
- **`_putenv_s` changes this process, and children inherit it.** `cl`, `build.exe`, and the `cl` that `build.exe` starts all see the saved paths.
- **`_MAX_ENV`** (32767, in `<stdlib.h>`) is the CRT's limit on one environment variable, terminator included. Handing `_putenv_s` a value that doesn't fit doesn't return an error: the process dies with `0xC0000409`. So `apply_env_file` checks both lengths before it joins them. `INCLUDE` and `LIB` need no check, because `fgets` never reads more than fits. The buffers are `static` because 96 KB is a lot for a 1 MB stack.
- **`MAX_PATH`, not `_MAX_PATH`.** Both are 260. `_MAX_PATH` is the CRT's name and `MAX_PATH` is Win32's. This file already includes `<windows.h>`, so it uses one name everywhere.
- **Every step reports failure.** `apply_env_file` reads all three rows before it sets anything, so an incomplete file changes nothing. A missing file returns false too, which is normal on the first start: `load_env` then runs `vcvars64.bat`. After that, any false means `devenv: no compiler`.
- **A stale file is harmless.** `compiler_works` fails, and the new dump's `PATH` goes in front of the stale one while `INCLUDE` and `LIB` are replaced. The dump itself starts from an empty environment, so stale directories never get saved.
- **`PATH` keeps its old value** after the compiler's directories, so your editor and other tools are still found.

**Checkpoint.** `devenv.c` changed, so stop `devenv` and run the bootstrap script from the Native Tools prompt. Then open an ordinary terminal, `cd` to the repository root, and run `.\devenv.exe`:

1. First start: `devenv: saved compiler paths don't work, running vcvars64.bat once`, then a build.
2. Stop it and start it again: no such line. The build starts at once.
3. Open `out\vcvars.env`, change one digit of the MSVC version everywhere, save, and start `devenv`. The line is back, the file is correct again, and the build works.

Measured here: 1.06 s with `vcvars64.bat`, 8 to 9 ms with the saved paths.

> [!note] What was run for §7 and §8
> On Windows with MSVC (`/W4`, no warnings), on a copy of this repository: red, green, a syntax error, a new test file, adding it to `COMPILE_TESTS`, and then editing it, all without restarting `devenv`; each result appeared about 1.0 s after the save. The three steps of §8's checkpoint, for the MSVC version and for the SDK version. §7 was also run on Ubuntu with `cc`, red and green. Nothing was run on macOS.

**Common failures**

- **`devenv: no compiler`**: the path in `VCVARS` doesn't exist. Find `vcvars64.bat` under your Visual Studio folder and correct it.
- **`LNK1104: cannot open file 'out\memory_test.exe'`**: the test program is open in a debugger. Close it and save again.
- **`LNK1104` or `LNK1168`, can't open `devenv.exe`, in the bootstrap script**: `devenv` is running. Stop it first.
- **You installed a newer MSVC and the old one is still there**: the saved paths still work, so they're kept. Delete `out\vcvars.env` to switch.

## 9. How `devenv` grows

It's the same program from here to the end of the roadmap. Each step changes a few lines:

| Lesson | What `devenv` gains |
| --- | --- |
| 00 | Save: compile and run the tests. Compiler paths from a saved file. |
| [01](01-platform-layer-tutorial.md#7.%20Improve%20%60devenv.c%60) | Runs on your platform layer: `run_process` and `sleep_ms` instead of its own. |
| [04](04-test-watch-tutorial.md) | Change detection becomes tested functions, and it names the directory that changed. |
| [17](17-builder-tutorial.md) | Nothing new: the build it already runs now also compiles the engine DLL and the host. |
| [18](18-reload-pipeline-tutorial.md) | A second set of sources: saving the engine runs `build.exe build_dll`, which builds only the hot-reloaded DLL. |
| [19](19-devenv-tutorial.md) | Opens your editor, starts the host, attaches raddbg. |

## 10. Predict, then check

Add a second test, then predict the output before you run it:

```c file:memory_test/bootstrap_test.c
// ... existing Bootstrap.RunsATest ...

UTEST(Bootstrap, KeepsGoingAfterAnExpect)
{
    EXPECT_EQ(1, 2);
    EXPECT_EQ(3, 4);
}
```

How many failure lines does it print, and what if the first check were `ASSERT_EQ`? `EXPECT_EQ` records both failures; `ASSERT_EQ` returns from the test after the first. Save it with `devenv` running, compare, then delete this test: it was only there to check your prediction, and leaving it would keep the build red.

## What you proved

- `build` compiles the tests with one explicit file list and passes the test program's status through. A red is visible both on screen and as exit status `1`.
- Tests are C99 and need no C++ or IDE.
- `devenv` is the only program you start. It recompiles the builder, rebuilds, and reruns the tests on every save, from any terminal, and repairs its own compiler paths.

What you haven't proved: the builder and `devenv` still depend on the shell through `system()`, the watch rule has no unit test yet (Lesson 04 adds them), and nothing here touches memory or files. **Next:** [01 · Platform layer](01-platform-layer-tutorial.md) gives the engine its own OS boundary (pages, files, processes) on Windows and POSIX, and both tools switch to it. Leave `devenv` running while you work through it.
