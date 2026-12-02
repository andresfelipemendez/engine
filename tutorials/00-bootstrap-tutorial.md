# 00 · Bootstrap: one command builds and runs the tests

> [!info] What you'll accomplish
> 🧹 **Remove** the Visual Studio projects and Google Test, so nothing but C source and a C compiler builds this engine.
>
> 📦 **Vendor** one header, `utest.h`, and write your first C99 test.
>
> 🔨 **Write** `build.c`, a tiny C program that compiles the tests and runs them. You type the compiler command once, to build `build.c` itself; after that, `build` does the rest.
>
> 🔴 **See a red**: a failing test prints its file and line, and `build` exits with status 1. Then turn it green.

**Prerequisites.** On Windows, open the **x64 Native Tools Command Prompt for VS** (there's a shortcut in the repository root) so `cl` is on `PATH`. On macOS or Linux, any terminal with `cc` (clang or GCC). Run every command in this lesson from the repository root.

## Where this fits

The engine's end goal is a host that rebuilds engine code, loads the new DLL beside the old one, and migrates live memory between them. That host will run a build tool on every change. This lesson starts that tool, in C, and uses it for the job you need first: compiling and running tests.

Until now, tests ran in Visual Studio's Test Explorer through Google Test, which is C++. That meant `extern "C"` blocks in every header, C++20 test files, a NuGet package, and a project file per library. Replacing all of it with one C program has three effects you'll rely on later:

- **Tests are C99**, like the engine. Library headers no longer need `#ifdef __cplusplus` guards.
- **The same builder runs on Windows and POSIX.** Lesson 01 adds `posix.c` next to `msvc.c`, and the same tests run against both.
- **The reload pipeline in Lesson 18 calls this builder.** Whatever you teach it here, the host can run later.

The approach follows Tsoding's [nob.h](https://github.com/tsoding/nob.h) ("no build"): the build script is a C program, built by the same compiler it drives. Lesson 17 adds nob's best trick, a builder that notices its own source changed and rebuilds itself.

## 1. Remove the Visual Studio projects

The `.c` and `.h` files stay. Only the project files and the Google Test package go. Run from the repository root:

```bat
git rm memorymigration/memorymigration.slnx memorymigration/memorymigration.vcxproj memorymigration/memorymigration.vcxproj.filters
git rm memorymigration/memory/memory.vcxproj memorymigration/memory/memory.vcxproj.filters
git rm memorymigration/memory_test/memory_test.vcxproj memorymigration/memory_test/packages.config memorymigration/memory_test/pch.h memorymigration/memory_test/pch.cpp
```

Delete the untracked NuGet folder too (`memorymigration\packages\` on Windows) and any `.vs\`, `x64\`, or `Debug\` folders Visual Studio left behind.

Your Google Test files, `test.cpp`, `arena_test.cpp`, and `lexer_test.cpp`, stay on disk for now. The builder compiles an explicit list of files, so it simply won't see them. Lesson 02 ports the arena tests, Lesson 05 onward ports `test.cpp`, and Lesson 12 ports the lexer tests, each one as you revisit it.

## 2. Vendor `utest.h`

[`utest.h`](https://github.com/sheredom/utest.h) is a single public-domain header by Neil Henning. It registers each test before `main` runs and prints output in the same shape as Google Test, so the `[ RUN ]` and `[  FAILED  ]` lines will look familiar. Download the exact version these lessons were checked against:

```bat
curl -L -o memorymigration/memory_test/utest.h https://raw.githubusercontent.com/sheredom/utest.h/fc4715da3b3e3bfa936cf69850f2cfe969ed85b7/utest.h
```

`curl` ships with Windows 10 and later. Commit `utest.h` with the rest of the source: a vendored header pinned to a known version means everyone builds the same test runner.

Two things to know before you write a test:

- **Assertions.** `ASSERT_EQ(expected, actual)` stops the test on failure; `EXPECT_EQ` records the failure and keeps going. The same pairs exist for `TRUE`, `FALSE`, `NE`, `LT`, `LE`, `GT`, `GE`, and `STREQ`. There's no `<<` message streaming as in Google Test; use the `_MSG` variants instead, for example `EXPECT_TRUE_MSG(ok, "parser rejected a valid field")`.
- **Failure output differs by compiler.** Under clang or GCC, a failed `EXPECT_EQ(4, 5)` prints both values (`Actual : 4 vs 5`). Under MSVC's C compiler it prints only the file, the line, and `Failure (Expected == Actual)`, because `utest.h` relies on a type-inference extension that MSVC's C mode lacks. When a value matters for diagnosis, add a `_MSG` or print it.

## 3. Write a test that must fail

A test runner that never reports failure is worse than none. So the first test is wrong on purpose: it checks that the whole chain, from assertion to process exit status, reports a red.

Create `test_main.c`. It's the only file allowed to define `main` and utest's global state. Lesson 03 adds the shared test arena here.

```c file:memorymigration/memory_test/test_main.c
#include "utest.h"

/* Defines utest's global state and a main() that runs every registered test. */
UTEST_MAIN()
```

Create the first test file:

```c file:memorymigration/memory_test/bootstrap_test.c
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
    "cl /nologo /std:c11 /W4 /Zi /Od /I memorymigration\\memory"          \
    " /Fo:out\\ /Fd:out\\ /Fe:" TEST_EXE                                  \
    " memorymigration\\memory_test\\test_main.c"                          \
    " memorymigration\\memory_test\\bootstrap_test.c"
#else
#define TEST_EXE "out/memory_test"
#define COMPILE_TESTS                                                     \
    "cc -std=c99 -Wall -Wextra -pedantic -g -I memorymigration/memory"   \
    " -o " TEST_EXE                                                       \
    " memorymigration/memory_test/test_main.c"                            \
    " memorymigration/memory_test/bootstrap_test.c"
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

## 5. Bootstrap scripts: the only compiler command you type

`build.c` has to be compiled once by hand. Put that one command in a script so you never type it again.

```bat file:build.bat
@echo off
if not exist out mkdir out
cl /nologo /std:c11 /W4 /Zi build.c /Fe:build.exe /Fo:out\ /Fd:out\ || exit /b 1
build.exe %*
```

```sh file:build.sh
#!/bin/sh
set -e
mkdir -p out
cc -std=c99 -Wall -Wextra -g -o build build.c
./build "$@"
```

On POSIX, make the script executable once: `chmod +x build.sh`. The `.gitignore` already ignores `build`, `*.exe`, and `out`, so none of these outputs show up in `git status`.

The repository root already has an older `build.bat` (`cl devenv.c`) and `build.c` ("Hello from build!"). Replace both entirely. `devenv.c` comes back in Lesson 17, built by this builder.

> [!failure] Red
> Run `build.bat` (Windows) or `./build.sh` (POSIX). Expect the compile lines, then:
>
> ```text
> [==========] Running 1 test cases.
> [ RUN      ] Bootstrap.ReportsAFailure
> memorymigration\memory_test\bootstrap_test.c:6: Failure (Expected == Actual)
> [  FAILED  ] Bootstrap.ReportsAFailure (…ns)
> [==========] 1 test cases ran.
> [  PASSED  ] 0 tests.
> [  FAILED  ] 1 tests, listed below:
> [  FAILED  ] Bootstrap.ReportsAFailure
> ```
>
> Under clang the failure line also shows `Expected : (3) == (1 + 1)` and `Actual : 3 vs 2`. Then check the status: `echo %ERRORLEVEL%` (cmd) or `echo $?` (sh) prints `1`.

This red proves the important part: the assertion failed, the test program exited 1, and the builder passed that status on. A script or editor task that calls `build` can now tell red from green.

> [!success] Green
> Change the expectation in `bootstrap_test.c` to `ASSERT_EQ(2, 1 + 1);` and rename the test to `Bootstrap.RunsATest`. Run the bootstrap script again. Expect `[  PASSED  ] 1 tests.` and exit status `0`.

From now on, after any edit, run `build.exe` (or `./build`) directly. You only rerun the script when `build.c` itself changes. Lesson 17 removes even that.

**Common failures**

- `'cl' is not recognized`: you're in a plain terminal. Open the x64 Native Tools Command Prompt and `cd` to the repository root.
- `Cannot open include file: 'utest.h'`: the download in §2 failed or saved somewhere else. Check `memorymigration\memory_test\utest.h` exists and starts with a comment, not an HTML error page.
- `LNK1104: cannot open file 'out\memory_test.exe'`: a previous run is still open, often in a debugger. Close it and rebuild.
- `multiple definition of 'utest_state'` or of `main`: `UTEST_MAIN()` appears in more than one file. Keep it only in `test_main.c`.

## 6. Debug without Visual Studio

`/Zi` writes `out\memory_test.pdb`. Open the test program in the RAD Debugger that's already in the repository root:

```bat
raddbg out\memory_test.exe --filter=Bootstrap.*
```

On POSIX, use `lldb out/memory_test -- '--filter=Bootstrap.*'` or `gdb --args out/memory_test '--filter=Bootstrap.*'`. Quote the filter: zsh, the default macOS shell, otherwise tries to expand `*` as a file pattern and stops with `no matches found`. The `--filter` argument goes to utest, so you can debug one test at a time. `out\memory_test.exe --list-tests` prints every registered name.

## 7. Predict, then check

Add a second test, then predict the output before you run it:

```c file:memorymigration/memory_test/bootstrap_test.c
// ... existing Bootstrap.RunsATest ...

UTEST(Bootstrap, KeepsGoingAfterAnExpect)
{
    EXPECT_EQ(1, 2);
    EXPECT_EQ(3, 4);
}
```

How many failure lines does it print, and what if the first check were `ASSERT_EQ`? `EXPECT_EQ` records both failures; `ASSERT_EQ` returns from the test after the first. Run it, compare, then delete this test: it was only there to check your prediction, and leaving it would keep the build red.

## What you proved

- `build` compiles the tests with one explicit file list and passes the test program's status through. A red is visible both on screen and as exit status `1`.
- Tests are C99 and need no C++ or IDE.

What you haven't proved: the builder still depends on the shell through `system()`, and nothing here touches memory or files. **Next:** [01 · Platform layer](01-platform-layer-tutorial.md) gives the engine its own OS boundary (pages, files, processes) on Windows and POSIX, and the builder switches to it.
