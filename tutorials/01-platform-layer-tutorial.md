# 01 · Platform layer: pages, files, and processes on Windows and POSIX

> [!info] What you'll accomplish
> 🧱 **Draw** the OS boundary: `platform.h` is the only interface the engine and tests see, and only `msvc.c` and `posix.c` include operating-system headers.
>
> 📄 **Reserve** a 32 GB address range, **commit** pages as you need them, and prove committed bytes keep their contents when the commitment grows.
>
> 📁 **Create, write, read, time-stamp, and delete** files through `PathView`, `ByteBuffer`, and `ByteView`, with no `fopen` or detached pointer/size arguments.
>
> ⚙️ **Run** a child process and read its exit code, then switch `build.c` from `system()` to your own `run_process`.
>
> 🔴 **Drive** every function from its own failing `utest` case, on Windows and POSIX.

**Prerequisites.** Finish [00 · Bootstrap](00-bootstrap-tutorial.md): `devenv` is running and `Bootstrap.RunsATest` passes. On Windows, work in the **x64 Native Tools Command Prompt for VS**; on macOS or Linux, any terminal with `cc`. Run every command from the repository root. The lessons assume a 64-bit build: the 32 GB reservation doesn't fit a 32-bit `size_t`.

## Where this fits

The engine's goal is a host that keeps engine state in memory it owns while engine code is rebuilt and reloaded. Three things in that sentence belong to the operating system: the memory ("owns"), the files the build reads and writes, and the compiler the build runs. Today they're scattered: `build.c` calls `system()`, `msvc.c` passes unterminated strings to `CreateFileA`, `close_file` does nothing, and there is no POSIX implementation at all.

This lesson gives the engine one OS boundary and tests every function behind it:

- **Pages** come first because they're why the layer exists. [Lesson 02](02-arena-tutorial.md)'s arena hands out slices of a block; [Lesson 03](03-lifetimes-tutorial.md) gets that block from `reserve_pages` and `commit_pages`; [Lesson 17](17-builder-tutorial.md)'s host reserves 32 GB once per engine instance and commits what the loaded engine asks for.
- **Files** feed Lesson 04's test watcher (`file_time`), Lesson 13's schema reader and code emitter (`open_file`, `read_file`, `create_file`, `write_file`), and the reload pipeline.
- **Processes** let the builder run the compiler and the test program without a shell, and let `devenv` run the builder (§7). The host never starts a process: it only loads what the build left on disk.

`platform.h` is the contract. `msvc.c` implements it for Windows and `posix.c` for macOS and Linux. Engine code and tests include only `platform.h`, so they never see `<windows.h>`, `HANDLE`, or `fork`.

> [!note] You can run only one implementation per machine
> Every red and green below shows both files, one after the other. On Windows you compile and run `msvc.c`; on a Mac or Linux box, `posix.c`. Write both anyway: the other one is checked the first time you build on that OS. The tests are the same file on both, so they're what keeps the two implementations honest. To run `posix.c` from this Windows PC, on WSL (x64) and on the Raspberry Pi (ARM64), see [Run the tests on Linux](run-tests-on-linux.md).

## 1. Draw the boundary

### 1.1 Rename the root `string.h`

If your checkout already has `engine_string.h`, skip the rename and verify that `platform.h` includes it. Earlier checkouts had a root `string.h` that defined `String`. It has the same name as the C library's `<string.h>`, and it includes `<string.h>` itself. That works only while the root isn't on an include path. The moment a compile line adds the root (`-I .` or `/I .`), every `#include <string.h>` finds the engine's file first, its include guard stops the second visit, and `strlen`, `memcmp`, and `memcpy` are never declared.

You can see it with a two-line file in a scratch folder that holds a copy of the root `string.h`:

```c
#include <string.h>
int main(void) { return (int)strlen("hp"); }
```

```text
$ cc -std=c99 -Wall -I . -c demo.c
./string.h:14:27: error: call to undeclared library function 'strlen' with type 'unsigned long (const char *)'; ...

> cl /nologo /std:c11 /W4 /I . /c demo.c
.\string.h(14): warning C4013: 'strlen' undefined; assuming extern returning int
```

MSVC's version is worse: it's only a warning, and a 64-bit `strlen` now "returns `int`". Search order rules: [GCC's `-I` and search path](https://gcc.gnu.org/onlinedocs/cpp/Search-Path.html) and [MSVC's `#include` directive](https://learn.microsoft.com/en-us/cpp/preprocessor/hash-include-directive-c-cpp). Rename the file so the problem can't happen:

```sh
git mv string.h engine_string.h
```

Open `engine_string.h` and rename its include guard so it can't collide with a system header's either:

```c file:engine_string.h
#ifndef ENGINE_STRING_H
#define ENGINE_STRING_H

// ... existing String, S(), String_equal, String_to_buf ...

#endif
```

`platform.h` includes it; you update that include in the next step. Lesson 00's `devenv.c` doesn't include it, so it keeps running your tests while you change it. Don't use `String_to_buf` for a filesystem path: it truncates instead of failing.

### 1.2 Give every memory range a type

A `String` is text with a byte length. A `PathView` names a filesystem entry with a byte length. They look the same in memory, but they are distinct C types: you can't accidentally pass a compiler command to `open_file`. A view borrows storage; it doesn't allocate, own, or extend its lifetime. A buffer borrows **writable storage**, and its capacity says how much can be written, not how much has been initialized.

Create `buffer.h` beside `platform.h` (or fill in the empty header if you already created it). It's header-only: the test program and builder both pick it up through `platform.h`.

```c file:buffer.h
#ifndef BUFFER_H
#define BUFFER_H

#include <stddef.h>

typedef struct ByteView {
    const unsigned char *data;
    size_t length;      /* initialized bytes */
} ByteView;

typedef struct ByteBuffer {
    unsigned char *data;
    size_t capacity;    /* writable bytes */
} ByteBuffer;

typedef struct CharBuffer {
    char *data;
    size_t capacity;    /* writable char slots, including room for a NUL */
} CharBuffer;

/* Use only with actual arrays at the declaration site, never pointers. */
#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define BYTE_BUFFER(a) ((ByteBuffer){ .data = (a), .capacity = sizeof(a) })
#define CHAR_BUFFER(a) ((CharBuffer){ .data = (a), .capacity = sizeof(a) })
/* String literals only. Write the payload, not the implicit terminator. */
#define BYTE_VIEW(lit) ((ByteView){ .data = (const unsigned char *)(lit), .length = sizeof(lit) - 1 })

#endif
```

`BYTE_BUFFER` takes an `unsigned char` array; `CHAR_BUFFER` takes a `char` array. These macros won't reliably reject pointers in portable C99: `sizeof(pointer)` measures the pointer, not its backing storage. Even an array parameter in a function is adjusted to a pointer (C99 [§6.7.5.3 ¶7 and §6.5.3.4 ¶3](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). For arena-backed storage, construct the view once where you know the extent: `(ByteBuffer){ .data = storage, .capacity = allocated_bytes }`. From there, pass the view, not the two members as separate arguments.

Use the same rule for **typed arrays**: declare the view next to the element type, e.g. `const Player *data` and `size_t count` for a read-only `PlayerSpan`. A writable array of initialized elements uses `Player *data` and `count`; a growable array needs both `count` and `capacity`, in **elements**, with `count <= capacity`. Don't use a `void *` array plus a stride when the element type is known. Keep real arrays as storage; wrap them when passing a range. §3.3 gives you a small typed-array test.

The rule is about ranges, not banning pointers or sizes. An OS handle isn't a range. Neither is `Error *` (one object) or the byte count in `reserve_pages` (a request, not a pointer's extent). `PlatformPages` already keeps its base and byte extents together. Unwrap ranges only where you call APIs that require separate arguments, such as `memcpy`, `ReadFile`, or `read`.

#### Write the contract in `platform.h`

Replace `platform.h` entirely. It keeps `PlatformKind`, `PlatformLibrary`, `load_env`, and `load_library` as they were, changes `PlatformFile`'s union, adds `PlatformPages`, and declares the whole API:

```c file:platform.h
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "error.h"
#include "engine_string.h"
#include "buffer.h"

/* Borrowed path bytes, no trailing NUL required. Engine-authored paths use UTF-8. */
typedef struct PathView {
    const char *data;
    size_t length;
} PathView;

/* String literals only. */
#define PATH_VIEW(lit) ((PathView){ .data = (lit), .length = sizeof(lit) - 1 })

typedef enum PlatformKind {
    KIND_WINDOWS,
    KIND_POSIX
} PlatformKind;

/* Platform ticks: 100 ns FILETIME on Windows, ns on POSIX. Compare only on one platform. */
typedef uint64_t FileTimeStamp;

typedef struct PlatformFile {
    PlatformKind kind;
    union {
        void *win_handle;
        int posix_fd;
    } native;
} PlatformFile;

typedef struct PlatformPages {
    unsigned char *base;
    size_t reserved;    /* bytes of address space, multiple of page_size() */
    size_t committed;   /* usable bytes from base, multiple of page_size(); never shrinks */
} PlatformPages;

typedef struct PlatformLibrary {
    PlatformKind kind;
    union {
        void* win_module;
        void* posix_handle;
    } native;
    char name[256];
} PlatformLibrary;

size_t page_size(void);
bool reserve_pages(size_t bytes, PlatformPages *out, Error *err);
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err);
void release_pages(PlatformPages *pages);

bool platform_path(PathView path, CharBuffer buffer, Error *err);
bool path_join(PathView directory, PathView leaf, CharBuffer dest, PathView *result, Error *err);
bool open_file(PathView path, PlatformFile *out, Error *err);
bool create_file(PathView path, PlatformFile *out, Error *err);
bool read_file(PlatformFile *file, ByteBuffer dest, ByteView *result, Error *err);
bool write_file(PlatformFile *file, ByteView source, Error *err);
bool close_file(PlatformFile *file, Error *err);
bool delete_file(PathView path, Error *err);
bool create_directory(PathView path, Error *err);
bool get_file_time(PlatformFile *file, FileTimeStamp *out, Error *err);
bool file_time(PathView path, FileTimeStamp *out, Error *err);

bool run_process(String command_line, int *exit_code, Error *err);
void sleep_ms(uint32_t milliseconds);

void load_env(void);
bool load_library(const char *name, PlatformLibrary *out, Error *err);

#endif
```

Three decisions to notice:

- **`PlatformFile` holds `void *win_handle` or `int posix_fd`.** The old union had `void *c_file`, a `FILE *` slot. POSIX files are integer descriptors from `open`, and these lessons never use `stdio` files. A `HANDLE` is a `void *`, so `platform.h` doesn't need `<windows.h>` to declare it.
- **Every fallible function returns `bool` and fills an `Error`.** The caller decides what to do; the message says which call failed and on what path. `close_file` used to return `void`; it can fail (a delayed write error is reported at close), so it returns `bool` now.
- **Paths, text, and raw bytes are different types.** `PathView` is for paths; `String` still handles text such as process commands. Use `ByteBuffer` for file read storage and `ByteView` for the initialized bytes returned by a read or supplied to a write. §3 builds and validates paths without silently truncating them.

`error.h` needs one fix too. Its `SET_ERROR` macro expands to `snprintf`, but the header doesn't include `<stdio.h>`; it has worked only because every file that uses it happened to include `<stdio.h>` first. Add the include so anything that includes `platform.h` can use `SET_ERROR`:

```c file:error.h
#ifndef ERROR_H
#define ERROR_H

#include <stdio.h>

// ... existing Error struct and SET_ERROR ...
```

`load_env` and `load_library` stay Windows-only for now: nothing calls them on POSIX, so `posix.c` doesn't define them and nothing fails to link. §7 gives `load_env` both versions. [Lesson 14](14-dll-migration-tutorial.md) adds the POSIX `load_library`.

### 1.3 Stub every function you'll call in the first build

Every red in this lesson must fail by assertion. A missing function is a link error, so each function first gets a stub that compiles, returns failure, and says so. Unused parameters get a `(void)` cast: without it, `-Wextra` and `/W4` (warning C4100) complain about every stub.

Create `posix.c` at the repository root:

```c file:posix.c
/* Feature-test macros must come before the first system header. */
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE

#include "platform.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

size_t page_size(void)
{
    return 0;
}

bool reserve_pages(size_t bytes, PlatformPages *out, Error *err)
{
    (void)bytes;
    (void)out;
    SET_ERROR(err, "reserve_pages: not implemented");
    return false;
}

bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    (void)pages;
    (void)bytes;
    SET_ERROR(err, "commit_pages: not implemented");
    return false;
}

void release_pages(PlatformPages *pages)
{
    (void)pages;
}

bool platform_path(PathView path, CharBuffer buffer, Error *err)
{
    (void)path;
    (void)buffer;
    SET_ERROR(err, "platform_path: not implemented");
    return false;
}

bool open_file(PathView path, PlatformFile *out, Error *err)
{
    (void)path;
    (void)out;
    SET_ERROR(err, "open_file: not implemented");
    return false;
}

bool create_file(PathView path, PlatformFile *out, Error *err)
{
    (void)path;
    (void)out;
    SET_ERROR(err, "create_file: not implemented");
    return false;
}

bool read_file(PlatformFile *file, ByteBuffer dest, ByteView *result, Error *err)
{
    (void)file;
    (void)dest;
    (void)result;
    SET_ERROR(err, "read_file: not implemented");
    return false;
}

bool write_file(PlatformFile *file, ByteView source, Error *err)
{
    (void)file;
    (void)source;
    SET_ERROR(err, "write_file: not implemented");
    return false;
}

bool close_file(PlatformFile *file, Error *err)
{
    (void)file;
    SET_ERROR(err, "close_file: not implemented");
    return false;
}

bool delete_file(PathView path, Error *err)
{
    (void)path;
    SET_ERROR(err, "delete_file: not implemented");
    return false;
}

bool create_directory(PathView path, Error *err)
{
    (void)path;
    SET_ERROR(err, "create_directory: not implemented");
    return false;
}

bool get_file_time(PlatformFile *file, FileTimeStamp *out, Error *err)
{
    (void)file;
    (void)out;
    SET_ERROR(err, "get_file_time: not implemented");
    return false;
}

bool file_time(PathView path, FileTimeStamp *out, Error *err)
{
    (void)path;
    (void)out;
    SET_ERROR(err, "file_time: not implemented");
    return false;
}

bool run_process(String command_line, int *exit_code, Error *err)
{
    (void)command_line;
    (void)exit_code;
    SET_ERROR(err, "run_process: not implemented");
    return false;
}

void sleep_ms(uint32_t milliseconds)
{
    (void)milliseconds;
}
```

The two `#define`s come first on purpose. The build compiles with `-std=c99`, which on glibc hides everything that isn't ISO C: `mmap`'s `MAP_ANON`, `fork`, `nanosleep`, `struct stat`'s `st_mtim`. [`_DEFAULT_SOURCE`](https://man7.org/linux/man-pages/man7/feature_test_macros.7.html) turns the POSIX and BSD declarations back on; `_DARWIN_C_SOURCE` does the same on macOS (see `man compat`). Both are read only when the first system header is processed, so they must precede every `#include`, including `platform.h`, which pulls in `<stdint.h>`.

Now open `msvc.c`. It already has `load_library`, `get_file_time`, `open_file`, `close_file`, `create_directory`, `load_env`, and `ErrorExit`. Keep them all, change the `open_file` and `create_directory` parameter types from `String` to `PathView` without changing their bodies yet, change `close_file` to the new signature, and add stubs for the rest. Replace the empty `close_file` with:

```c file:msvc.c
// ... existing open_file ...

bool close_file(PlatformFile *file, Error *err)
{
    (void)file;
    SET_ERROR(err, "close_file: not implemented");
    return false;
}

// ... existing create_directory ...
```

Then, right after the existing `create_directory` and before `load_env`, paste the stubs for `page_size`, `reserve_pages`, `commit_pages`, `release_pages`, `platform_path`, `create_file`, `read_file`, `write_file`, `delete_file`, `file_time`, `run_process`, and `sleep_ms`: the same text as in `posix.c` above. Leave the existing `open_file`, `create_directory`, and `get_file_time` bodies alone; their tests will tell you what to change. Add the `path_join` stub in §3.2 when its first test needs it.

### 1.4 Add the test file to the build

Create `memory_test/platform_test.c`. **Include root headers relative to the test file**, e.g. `#include "../platform.h"` (or `"../error.h"` if a test needs only that). The compile line adds `memory/`, not the repository root, to the include path. `platform.h` still finds `buffer.h` and `engine_string.h` beside itself.

```c file:memory_test/platform_test.c
#include "utest.h"
#include "../platform.h"

#include <string.h>
```

`<string.h>` is for `strstr` and `strlen` in assertions. Tests use it for comparing memory, never for files.

Open `build.c` (still the Lesson 00 version) and add two lines to the end of **both** `COMPILE_TESTS` lists: the test file, then the platform implementation. The `bootstrap_test.c` line gains a trailing `\`.

```c file:build.c
#ifdef _WIN32
// ... existing TEST_EXE and COMPILE_TESTS lines ...
    " memory_test\\bootstrap_test.c"                     \
    " memory_test\\platform_test.c"                      \
    " msvc.c"
#else
// ... existing TEST_EXE and COMPILE_TESTS lines ...
    " memory_test/bootstrap_test.c"                       \
    " memory_test/platform_test.c"                        \
    " posix.c"
#endif
```

Keep the platform file last: later lessons add their test and library lines directly after `platform_test.c` (Lesson 02 adds `arena_test.c` and `arena.c` there).

**Checkpoint.** Save. `devenv` recompiles `build.c` before every build, so the new file list takes effect by itself. Expect `[  PASSED  ] 1 tests.` and `==== PASS ====`.

To run one group of tests, call the test program directly with a filter: `out\memory_test.exe --filter=Pages.*` on Windows, `out/memory_test '--filter=Pages.*'` on POSIX. Quote it on POSIX: zsh (the macOS default) reports `no matches found` for an unquoted `*`, and bash would expand it if a file matched.

- `C1083: Cannot open include file: 'string.h'` from `platform.h`, or `'engine_string.h' file not found`: the rename and the include disagree. `platform.h` must say `#include "engine_string.h"` and the file must exist at the root.
- `unresolved external symbol` / `Undefined symbols` for a platform function: that function has no stub in the `.c` file you're building.

### 1.5 How these tests drive OS wrappers

Most functions here are a thin wrapper over one OS call. They still follow the usual loop, adapted:

- **The stub gives the red**, by assertion: `ASSERT_TRUE(reserve_pages(...))` fails because the stub returns `false`.
- **Where the function has its own logic** (rounding in `commit_pages`, the fit check in `platform_path`, the exit code in `run_process`), fake the green first, then add a test that breaks the fake.
- **Where it's one OS call**, there's nothing to triangulate: the real call is the green, and the test pins the property the rest of the engine relies on. A test that passes on its first run gets a mutation check: break one line, watch it go red, put it back.

Two test-design rules carry through the lesson. Every test that touches memory or a file first `ASSERT`s that the call providing it succeeded, because `ASSERT_*` returns from the test and `EXPECT_*` doesn't. And when a red would otherwise write out of bounds, the test owns more storage than it advertises, so the red is a wrong value instead of a corrupted stack.

## 2. Pages

### Reserve, commit, touch

Windows and POSIX both separate three things the C library's `malloc` hides:

| State | What you have | Counts against the commit limit? | Uses physical RAM? | Access |
| --- | --- | --- | --- | --- |
| Reserved | A range of addresses nobody else can take | No | No | Faults |
| Committed | A promise that those pages can be backed | Yes, the whole range | No, not yet | Reads zero, writes work |
| Touched | A page the program actually read or wrote | Yes | Yes, that page | Normal |

Microsoft's [`VirtualAlloc` reference](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc) says both halves of that table in the `MEM_COMMIT` row: it "allocates memory charges (from the overall size of memory and the paging files on disk) for the specified reserved memory pages", and "actual physical pages are not allocated unless/until the virtual addresses are actually accessed." `MEM_RESERVE` "reserves a range of the process's virtual address space without allocating any actual physical storage in memory or in the paging file on disk." The same page answers the question this lesson depends on: "An attempt to commit a page that is already committed does not cause the function to fail."

POSIX has the same three states through different calls. [`mmap`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/mmap.html) with `PROT_NONE` and `MAP_ANON` (POSIX.1-2024 lists it as a synonym for `MAP_ANONYMOUS`) creates a mapping of which "the implementation shall not permit any access". [`mprotect`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/mprotect.html) to `PROT_READ | PROT_WRITE` makes a prefix usable, and [`munmap`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/munmap.html) gives it all back. Linux charges commit when a private mapping becomes writable and, by default, overcommits; macOS doesn't account commit at all. Either way, the kernel hands out a physical page only on first touch.

**Why the engine reserves 32 GB and commits less.** Committing is what costs: it uses up the machine's commit limit (RAM plus page file) even for pages nobody touches. Reserving costs only address space, and a 64-bit process has terabytes of it. So the host reserves 32 GB once per engine instance and commits only what the loaded engine reports it needs. When a rebuilt V2 needs more, the host commits a longer prefix of the *same* range: the block's base address never changes, every pointer into it stays valid, and the V1 bytes already there stay put. Committing 32 GB up front would fail outright on most machines; reserving it never does.

> [!warning] Never touch uncommitted memory in a test
> Reading or writing a reserved page that isn't committed is an access violation on Windows and `SIGSEGV` or `SIGBUS` on POSIX. It isn't a failed assertion: the test program dies, utest prints nothing for that test, and every test after it never runs. That's why each page test below `ASSERT`s that `commit_pages` succeeded and checks `committed` *before* it writes a byte, and why no test tries to prove that reserved memory is inaccessible.

### 2.1 `page_size`

Everything else is measured in pages, so start with their size. It's a power of two of at least 4 KiB: 4096 on x64 Windows and Linux, 16384 on Apple Silicon.

Add the first test to `platform_test.c`, below the includes:

```c file:memory_test/platform_test.c
// ... existing includes ...

UTEST(Pages, PageSizeIsAPowerOfTwo)
{
    size_t page = page_size();

    ASSERT_GE(page, (size_t)4096);
    /* A power of two has exactly one bit set, so clearing the lowest set bit leaves 0. */
    EXPECT_EQ((size_t)0, page & (page - 1));
}
```

> [!failure] Red
> Save. Expect:
>
> ```text
> [ RUN      ] Pages.PageSizeIsAPowerOfTwo
> memory_test/platform_test.c:12: Failure
>   Expected : (page) >= ((size_t)4096)
>     Actual : 0 vs 4096
> ```
>
> MSVC prints only `platform_test.c:12: Failure (Expected >= Actual)`. The line number depends on your file.

Each OS reports the page size; ask it. [`GetSystemInfo`](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/ns-sysinfoapi-system_info) fills `dwPageSize`; POSIX has [`sysconf(_SC_PAGESIZE)`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/sysconf.html).

```c file:msvc.c
size_t page_size(void)
{
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return (size_t)info.dwPageSize;
}
```

```c file:posix.c
size_t page_size(void)
{
    return (size_t)sysconf(_SC_PAGESIZE);
}
```

> [!success] Green
> Rerun. Expect `[  PASSED  ] 2 tests.`

Why not fake it with `return 4096;`? On an x64 machine that passes, and nothing short of an Apple Silicon Mac would break it. There's no logic to triangulate, only a fact to ask for.

### 2.2 `reserve_pages`

A reservation must start on a page boundary (every later commit is a whole number of pages from `base`) and start with nothing committed.

```c file:memory_test/platform_test.c
// ... existing Pages.PageSizeIsAPowerOfTwo ...

UTEST(Pages, ReserveReturnsAlignedBaseWithNothingCommitted)
{
    Error err = {0};
    PlatformPages pages = {0};
    size_t page = page_size();

    ASSERT_TRUE_MSG(reserve_pages(page, &pages, &err), err.message);
    EXPECT_TRUE(pages.base != NULL);
    EXPECT_EQ((uintptr_t)0, (uintptr_t)pages.base % page);
    EXPECT_EQ(page, pages.reserved);
    EXPECT_EQ((size_t)0, pages.committed);

    release_pages(&pages);
}
```

`release_pages` is still a stub, so this test leaks one page of address space per run until §2.3. That's harmless: the process exits right after.

> [!failure] Red
> ```text
> [ RUN      ] Pages.ReserveReturnsAlignedBaseWithNothingCommitted
> ...platform_test.c:NN: Failure
>   Expected : true
>     Actual : false
>    Message : reserve_pages: not implemented
> ```

Call the OS with the byte count you were given. `MEM_RESERVE` with `PAGE_NOACCESS` on Windows, `PROT_NONE` on POSIX: addresses only.

```c file:msvc.c
bool reserve_pages(size_t bytes, PlatformPages *out, Error *err)
{
    /* MEM_RESERVE claims addresses only: no commit charge, no physical pages. */
    void *base = VirtualAlloc(NULL, bytes, MEM_RESERVE, PAGE_NOACCESS);
    if (base == NULL) {
        SET_ERROR(err, "reserve_pages: VirtualAlloc of %zu bytes failed, err=%lu", bytes, GetLastError());
        return false;
    }

    out->base = base;
    out->reserved = bytes;
    out->committed = 0;
    return true;
}
```

```c file:posix.c
bool reserve_pages(size_t bytes, PlatformPages *out, Error *err)
{
    /* PROT_NONE: addresses only. Any access faults until commit_pages. */
    void *base = mmap(NULL, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (base == MAP_FAILED) {
        SET_ERROR(err, "reserve_pages: mmap of %zu bytes failed: %s", bytes, strerror(errno));
        return false;
    }

    out->base = base;
    out->reserved = bytes;
    out->committed = 0;
    return true;
}
```

> [!success] Green
> Rerun. Both `Pages` tests pass.

`mmap` returns `MAP_FAILED`, not `NULL`, on failure. Windows aligns a reservation to the *allocation granularity* (64 KiB), which is a multiple of the page size, so the alignment check holds on both.

The contract says `reserved` is a multiple of `page_size()`, but this version stores whatever you asked for. Ask for one byte more than a page:

```c file:memory_test/platform_test.c
// ... existing Pages.ReserveReturnsAlignedBaseWithNothingCommitted ...

UTEST(Pages, ReserveRoundsUpToAWholePage)
{
    Error err = {0};
    PlatformPages pages = {0};
    size_t page = page_size();

    ASSERT_TRUE_MSG(reserve_pages(page + 1, &pages, &err), err.message);
    EXPECT_EQ(2 * page, pages.reserved);

    release_pages(&pages);
}
```

> [!failure] Red
> `Pages.ReserveRoundsUpToAWholePage` fails: on a 16 KiB-page Mac, `Actual : 32768 vs 16385`. Both OSes did reserve two pages; your struct just doesn't say so.

Round up before calling the OS. With a 4096-byte page and 4097 bytes requested: `4097 + 4095 = 8192`, `8192 / 4096 = 2` pages, `2 * 4096 = 8192` bytes. An exact multiple stays put: `(4096 + 4095) / 4096 = 1`. Replace the first lines of both `reserve_pages` bodies and pass `reserved` to the OS and the struct:

```c file:msvc.c
bool reserve_pages(size_t bytes, PlatformPages *out, Error *err)
{
    size_t page = page_size();
    size_t reserved = ((bytes + (page - 1)) / page) * page;

    /* MEM_RESERVE claims addresses only: no commit charge, no physical pages. */
    void *base = VirtualAlloc(NULL, reserved, MEM_RESERVE, PAGE_NOACCESS);
    if (base == NULL) {
        SET_ERROR(err, "reserve_pages: VirtualAlloc of %zu bytes failed, err=%lu", reserved, GetLastError());
        return false;
    }

    out->base = base;
    out->reserved = reserved;
    out->committed = 0;
    return true;
}
```

```c file:posix.c
bool reserve_pages(size_t bytes, PlatformPages *out, Error *err)
{
    size_t page = page_size();
    size_t reserved = ((bytes + (page - 1)) / page) * page;

    /* PROT_NONE: addresses only. Any access faults until commit_pages. */
    void *base = mmap(NULL, reserved, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (base == MAP_FAILED) {
        SET_ERROR(err, "reserve_pages: mmap of %zu bytes failed: %s", reserved, strerror(errno));
        return false;
    }

    out->base = base;
    out->reserved = reserved;
    out->committed = 0;
    return true;
}
```

> [!success] Green
> Rerun. All three `Pages` tests pass.

### 2.3 `release_pages`

Releasing gives the whole range back and leaves an empty struct, so a stale `base` can't be used by accident.

```c file:memory_test/platform_test.c
// ... existing Pages.ReserveRoundsUpToAWholePage ...

UTEST(Pages, ReleaseZeroesTheStruct)
{
    Error err = {0};
    PlatformPages pages = {0};

    ASSERT_TRUE_MSG(reserve_pages(page_size(), &pages, &err), err.message);
    release_pages(&pages);

    EXPECT_TRUE(pages.base == NULL);
    EXPECT_EQ((size_t)0, pages.reserved);
    EXPECT_EQ((size_t)0, pages.committed);
}
```

> [!failure] Red
> `Pages.ReleaseZeroesTheStruct` fails on `pages.base == NULL` and on `reserved`.

[`VirtualFree`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualfree) with `MEM_RELEASE` requires a size of 0 and frees the whole reservation, committed pages included. `munmap` needs the length.

```c file:msvc.c
void release_pages(PlatformPages *pages)
{
    /* MEM_RELEASE requires size 0 and frees the whole reservation. */
    VirtualFree(pages->base, 0, MEM_RELEASE);
    PlatformPages empty = {0};
    *pages = empty;
}
```

```c file:posix.c
void release_pages(PlatformPages *pages)
{
    munmap(pages->base, pages->reserved);
    PlatformPages empty = {0};
    *pages = empty;
}
```

> [!success] Green
> Rerun. Four `Pages` tests pass.

### 2.4 `commit_pages`

`commit_pages(pages, bytes)` makes `[base, base + bytes)` usable. Start with the property everything else needs: committed bytes can be written and read back.

```c file:memory_test/platform_test.c
// ... existing Pages.ReleaseZeroesTheStruct ...

UTEST(Pages, CommitMakesBytesWritable)
{
    Error err = {0};
    PlatformPages pages = {0};
    size_t page = page_size();
    ASSERT_TRUE_MSG(reserve_pages(4 * page, &pages, &err), err.message);

    /* ASSERT, not EXPECT: touching the bytes before a successful commit would crash the run. */
    ASSERT_TRUE_MSG(commit_pages(&pages, page, &err), err.message);
    ASSERT_EQ(page, pages.committed);

    pages.base[0] = 0x37;
    pages.base[page - 1] = 0x12;
    EXPECT_EQ(0x37, pages.base[0]);
    EXPECT_EQ(0x12, pages.base[page - 1]);

    release_pages(&pages);
}
```

The writes hit the first and last byte of the committed page; neither is past it.

> [!failure] Red
> `Pages.CommitMakesBytesWritable` stops at the first `ASSERT` with `Message : commit_pages: not implemented`. The writes never run.

Change the protection of the first `bytes` and record them. On Windows, `VirtualAlloc` with `MEM_COMMIT` on an address inside a reservation commits there.

```c file:msvc.c
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    if (VirtualAlloc(pages->base, bytes, MEM_COMMIT, PAGE_READWRITE) == NULL) {
        SET_ERROR(err, "commit_pages: VirtualAlloc of %zu bytes failed, err=%lu", bytes, GetLastError());
        return false;
    }
    pages->committed = bytes;
    return true;
}
```

```c file:posix.c
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    if (mprotect(pages->base, bytes, PROT_READ | PROT_WRITE) != 0) {
        SET_ERROR(err, "commit_pages: mprotect of %zu bytes failed: %s", bytes, strerror(errno));
        return false;
    }
    pages->committed = bytes;
    return true;
}
```

> [!success] Green
> Rerun. `Pages.CommitMakesBytesWritable` passes.

`committed = bytes` is a fake: the test asked for exactly one page. Both OSes commit whole pages, so asking for one byte commits a page too, and `committed` should say so:

```c file:memory_test/platform_test.c
// ... existing Pages.CommitMakesBytesWritable ...

UTEST(Pages, CommitRoundsUpToAWholePage)
{
    Error err = {0};
    PlatformPages pages = {0};
    size_t page = page_size();
    ASSERT_TRUE_MSG(reserve_pages(4 * page, &pages, &err), err.message);

    ASSERT_TRUE_MSG(commit_pages(&pages, 1, &err), err.message);
    EXPECT_EQ(page, pages.committed);

    release_pages(&pages);
}
```

> [!failure] Red
> `Expected : (page) == (pages.committed)`, `Actual : 16384 vs 1` (or `4096 vs 1`).

Round the same way `reserve_pages` does and commit the rounded size:

```c file:msvc.c
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    size_t page = page_size();
    size_t rounded = ((bytes + (page - 1)) / page) * page;

    if (VirtualAlloc(pages->base, rounded, MEM_COMMIT, PAGE_READWRITE) == NULL) {
        SET_ERROR(err, "commit_pages: VirtualAlloc of %zu bytes failed, err=%lu", rounded, GetLastError());
        return false;
    }
    pages->committed = rounded;
    return true;
}
```

```c file:posix.c
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    size_t page = page_size();
    size_t rounded = ((bytes + (page - 1)) / page) * page;

    if (mprotect(pages->base, rounded, PROT_READ | PROT_WRITE) != 0) {
        SET_ERROR(err, "commit_pages: mprotect of %zu bytes failed: %s", rounded, strerror(errno));
        return false;
    }
    pages->committed = rounded;
    return true;
}
```

> [!success] Green
> Rerun. Six `Pages` tests pass.

Now the property the reload depends on: when V2 needs a longer prefix, committing it must not disturb the bytes V1 left in the first part.

```c file:memory_test/platform_test.c
// ... existing Pages.CommitRoundsUpToAWholePage ...

UTEST(Pages, CommitAgainKeepsContents)
{
    Error err = {0};
    PlatformPages pages = {0};
    size_t page = page_size();
    ASSERT_TRUE_MSG(reserve_pages(4 * page, &pages, &err), err.message);
    ASSERT_TRUE_MSG(commit_pages(&pages, page, &err), err.message);
    pages.base[0] = 0x37;

    /* Grow from one page to two: the first page must keep its byte. */
    ASSERT_TRUE_MSG(commit_pages(&pages, 2 * page, &err), err.message);
    ASSERT_EQ(2 * page, pages.committed);
    EXPECT_EQ(0x37, pages.base[0]);
    pages.base[page] = 0x12;
    EXPECT_EQ(0x12, pages.base[page]);

    release_pages(&pages);
}
```

This passes on its first run: recommitting committed pages is allowed on Windows (quoted above), and `mprotect` changes only protection. **Mutation check:** make your implementation discard the old pages, the way a "commit" written as a fresh mapping would. On POSIX, replace the `mprotect` condition with `mmap(pages->base, rounded, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0) == MAP_FAILED`. On Windows, add `if (pages->committed > 0) { VirtualFree(pages->base, pages->committed, MEM_DECOMMIT); }` before the `VirtualAlloc`. Either way the test reports `0x37 == pages.base[0]` failed: the new pages are zero. Undo the change.

Next: asking for less than you already have must not shrink `committed`. A smaller V2 is still in the same block, and the bytes past its end are still committed.

```c file:memory_test/platform_test.c
// ... existing Pages.CommitAgainKeepsContents ...

UTEST(Pages, CommitNeverShrinks)
{
    Error err = {0};
    PlatformPages pages = {0};
    size_t page = page_size();
    ASSERT_TRUE_MSG(reserve_pages(4 * page, &pages, &err), err.message);
    ASSERT_TRUE_MSG(commit_pages(&pages, 2 * page, &err), err.message);

    ASSERT_TRUE_MSG(commit_pages(&pages, 1, &err), err.message);
    EXPECT_EQ(2 * page, pages.committed);

    release_pages(&pages);
}
```

> [!failure] Red
> `Actual : 32768 vs 16384`: the second call set `committed` to one page, though two are still usable.

Add an early return after rounding, in both files:

```c file:msvc.c
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    size_t page = page_size();
    size_t rounded = ((bytes + (page - 1)) / page) * page;
    if (rounded <= pages->committed) {
        return true;
    }

    // ... existing VirtualAlloc call and committed = rounded ...
}
```

```c file:posix.c
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    size_t page = page_size();
    size_t rounded = ((bytes + (page - 1)) / page) * page;
    if (rounded <= pages->committed) {
        return true;
    }

    // ... existing mprotect call and committed = rounded ...
}
```

> [!success] Green
> Rerun. Eight `Pages` tests pass.

Last rule: a commit can't run past the reservation. Without a check, Windows fails only because the next addresses aren't part of the reservation, and POSIX `mprotect` may *succeed* if another mapping happens to sit right after yours, silently changing that mapping's protection. Neither is something to rely on, and neither makes a deterministic red. So this test uses the "more storage than advertised" trick: reserve two real pages, then tell `commit_pages` the reservation is one page.

```c file:memory_test/platform_test.c
// ... existing Pages.CommitNeverShrinks ...

UTEST(Pages, CommitPastReservedFails)
{
    Error err = {0};
    PlatformPages pages = {0};
    size_t page = page_size();
    ASSERT_TRUE_MSG(reserve_pages(2 * page, &pages, &err), err.message);
    ASSERT_TRUE_MSG(commit_pages(&pages, page, &err), err.message);

    /* Real reservation: two pages. Advertised: one. Without the check, the OS would succeed. */
    pages.reserved = page;
    EXPECT_FALSE(commit_pages(&pages, 2 * page, &err));
    EXPECT_TRUE(strstr(err.message, "reserved") != NULL);
    EXPECT_EQ(page, pages.committed);

    pages.reserved = 2 * page;
    release_pages(&pages);
}
```

The test restores the real size before `release_pages`, which needs it on POSIX.

> [!failure] Red
> Three failures: `commit_pages` returned `true`, the message doesn't mention `reserved`, and `committed` grew to two pages. The OS committed the second real page, which is safe here because the test owns it.

Check the request before rounding, at the top of both `commit_pages` bodies:

```c file:msvc.c
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    /* Check before rounding: reserved is a page multiple, so bytes <= reserved cannot round past it. */
    if (bytes > pages->reserved) {
        SET_ERROR(err, "commit_pages: %zu bytes is past the %zu reserved", bytes, pages->reserved);
        return false;
    }

    size_t page = page_size();
    size_t rounded = ((bytes + (page - 1)) / page) * page;
    if (rounded <= pages->committed) {
        return true;
    }

    /* Recommitting the already-committed prefix is allowed and keeps its contents. */
    if (VirtualAlloc(pages->base, rounded, MEM_COMMIT, PAGE_READWRITE) == NULL) {
        SET_ERROR(err, "commit_pages: VirtualAlloc of %zu bytes failed, err=%lu", rounded, GetLastError());
        return false;
    }
    pages->committed = rounded;
    return true;
}
```

```c file:posix.c
bool commit_pages(PlatformPages *pages, size_t bytes, Error *err)
{
    /* Check before rounding: reserved is a page multiple, so bytes <= reserved cannot round past it. */
    if (bytes > pages->reserved) {
        SET_ERROR(err, "commit_pages: %zu bytes is past the %zu reserved", bytes, pages->reserved);
        return false;
    }

    size_t page = page_size();
    size_t rounded = ((bytes + (page - 1)) / page) * page;
    if (rounded <= pages->committed) {
        return true;
    }

    if (mprotect(pages->base, rounded, PROT_READ | PROT_WRITE) != 0) {
        SET_ERROR(err, "commit_pages: mprotect of %zu bytes failed: %s", rounded, strerror(errno));
        return false;
    }
    pages->committed = rounded;
    return true;
}
```

> [!success] Green
> Rerun. Nine `Pages` tests pass.

Why compare before rounding? With `reserved = 8192` (two 4 KiB pages), `bytes = 8193` is caught by `8193 > 8192`. Any `bytes <= 8192` rounds to at most 8192, because `reserved` is itself a page multiple. Checking first also keeps a huge `bytes` from wrapping in `bytes + (page - 1)`.

### 2.5 Reserve the engine's real size

The host will reserve `32ull << 30` bytes. Prove that works on your machine and that one page of it is usable:

```c file:memory_test/platform_test.c
// ... existing Pages.CommitPastReservedFails ...

UTEST(Pages, ReservesHugeRangeCommitsOnePage)
{
    Error err = {0};
    PlatformPages pages = {0};
    size_t size_32gb = (size_t)32 << 30;

    ASSERT_TRUE_MSG(reserve_pages(size_32gb, &pages, &err), err.message);
    ASSERT_TRUE_MSG(commit_pages(&pages, 1, &err), err.message);
    pages.base[0] = 0x37;
    EXPECT_EQ(0x37, pages.base[0]);
    EXPECT_EQ(size_32gb, pages.reserved);

    release_pages(&pages);
}
```

`(size_t)32 << 30` is 34,359,738,368 bytes (`0x800000000`); it needs a 64-bit `size_t`.

This passes on the first run. **Mutation check, with an honest result:** change `reserve_pages` to commit everything up front (`MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE` on Windows; `PROT_READ | PROT_WRITE` on POSIX). On a Windows machine whose commit limit (RAM plus page file) is under 32 GB, the reserve should fail and the test go red with `err=1455` (`ERROR_COMMITMENT_LIMIT`). On every machine this lesson was checked on, it stayed green: the Windows machine's commit limit is above 32 GB, macOS doesn't account commit, and Linux in its default overcommit mode (`/proc/sys/vm/overcommit_memory` is `0`) refuses only a mapping larger than its RAM and swap together. So the test proves the reservation size works on your machine; it can't prove you didn't over-commit. Undo the change.

**Checkpoint.** Save; the run reports `[  PASSED  ] 11 tests.` (the bootstrap test plus ten `Pages` tests).

- The process dies with an access violation, `Segmentation fault`, or `Bus error` and utest prints no `FAILED` line: a test touched a byte past `committed`. Check that every write is below `pages.committed` and comes after an `ASSERT` on `commit_pages`.

## 3. Paths and arrays

### 3.1 Terminate a path without truncating it

The native file APIs used here need a NUL-terminated name. `PathView` makes no such promise. Start with `platform_path`: copy an exact byte span into a `CharBuffer` and append a NUL. POSIX will use this directly; Windows will convert to UTF-16 before calling the file API. Add the following tests below the `Pages` tests in `memory_test/platform_test.c`. From the repository root, run `out\memory_test.exe --filter=PlatformPath.*` on Windows or `out/memory_test '--filter=PlatformPath.*'` on POSIX after a save has rebuilt it.

```c file:memory_test/platform_test.c
// ... existing Pages tests ...

UTEST(PlatformPath, CopiesAndTerminates)
{
    Error err = {0};
    char buffer[16] = {0};

    ASSERT_TRUE_MSG(platform_path(PATH_VIEW("out/a.txt"), CHAR_BUFFER(buffer), &err), err.message);
    EXPECT_STREQ("out/a.txt", buffer);
}
```

> [!failure] Red
> `PlatformPath.CopiesAndTerminates` fails with `Message : platform_path: not implemented`.

Fake it with the assumption the existing `open_file` makes: the source already ends in a terminator, so copy it too.

```c file:msvc.c
bool platform_path(PathView path, CharBuffer buffer, Error *err)
{

    (void)err;
    /* fake: PATH_VIEW() literals happen to carry a terminator, so copy it too. */
    memcpy(buffer.data, path.data, path.length + 1);
    return true;
}
```

Use the identical body in `posix.c`.

> [!success] Green
> Rerun. `PlatformPath.CopiesAndTerminates` passes.

Break the assumption with a real slice: the first two bytes of `"hp 37"`.

```c file:memory_test/platform_test.c
// ... existing PlatformPath.CopiesAndTerminates ...

UTEST(PlatformPath, CopiesOnlyTheSlice)
{
    Error err = {0};
    char buffer[16] = {0};
    /* The first two bytes of a longer string: no terminator after "hp". */
    PathView slice = { .data = "hp 37", .length = 2 };

    ASSERT_TRUE_MSG(platform_path(slice, CHAR_BUFFER(buffer), &err), err.message);
    EXPECT_STREQ("hp", buffer);
}
```

> [!failure] Red
> `Expected : "hp"`, `Actual : "hp "`. The fake copied the space that follows the slice. The buffer was zero-filled, so the result is still terminated and the comparison is safe.

Copy exactly `length` bytes and write the terminator yourself:

```c file:msvc.c
bool platform_path(PathView path, CharBuffer buffer, Error *err)
{

    (void)err;
    memcpy(buffer.data, path.data, path.length);
    buffer.data[path.length] = '\0';
    return true;
}
```

Same body in `posix.c`.

> [!success] Green
> Rerun. Both `PlatformPath` tests pass.

Now the buffer size. `"abcd"` needs five bytes: four characters and the terminator. Advertise four. The red would write five bytes, so the test owns eight and advertises four:

```c file:memory_test/platform_test.c
// ... existing PlatformPath.CopiesOnlyTheSlice ...

UTEST(PlatformPath, RejectsOneByteTooFew)
{
    Error err = {0};
    /* Real storage: 8 bytes. Advertised: 4, one short of "abcd" plus its terminator. */
    char buffer[8] = {0};

    CharBuffer advertised = { .data = buffer, .capacity = 4 };
    EXPECT_FALSE(platform_path(PATH_VIEW("abcd"), advertised, &err));
    EXPECT_TRUE(strstr(err.message, "capacity") != NULL);
    EXPECT_EQ(0, buffer[0]);
}
```

> [!failure] Red
> Three failures: it returned `true`, the message is empty, and `buffer[0]` is `'a'`.

Name the requirement, compare, then copy. This is the final version, in both files:

```c file:msvc.c
bool platform_path(PathView path, CharBuffer buffer, Error *err)
{
    if (path.length == 0) {
        SET_ERROR(err, "platform_path: empty path");
        return false;
    }
    return copy_native_text((String){ .data = path.data, .length = path.length }, buffer, err);
}
```

In **both** adapters, insert this private helper immediately above `platform_path`. `run_process` will also use it; a command line needs termination but is not a path. Source and destination must not overlap. The caller supplies valid backing storage for each extent.

```c file:msvc.c
static bool copy_native_text(String text, CharBuffer dest, Error *err)
{
    /* Leave one slot for NUL. Compare before adding or indexing. */
    if (text.length >= dest.capacity) {
        SET_ERROR(err, "native text: %zu payload bytes exceed capacity %zu with terminator",
                  text.length, dest.capacity);
        return false;
    }
    if (text.length != 0) {
        if (memchr(text.data, '\0', text.length) != NULL) {
            SET_ERROR(err, "native text: embedded NUL");
            return false;
        }
        memcpy(dest.data, text.data, text.length);
    }
    dest.data[text.length] = '\0';
    return true;
}
```

In `posix.c` the two functions are identical. Replace its `platform_path` stub with both, the helper first:

```c file:posix.c
static bool copy_native_text(String text, CharBuffer dest, Error *err)
{
    /* Leave one slot for NUL. Compare before adding or indexing. */
    if (text.length >= dest.capacity) {
        SET_ERROR(err, "native text: %zu payload bytes exceed capacity %zu with terminator",
                  text.length, dest.capacity);
        return false;
    }
    if (text.length != 0) {
        if (memchr(text.data, '\0', text.length) != NULL) {
            SET_ERROR(err, "native text: embedded NUL");
            return false;
        }
        memcpy(dest.data, text.data, text.length);
    }
    dest.data[text.length] = '\0';
    return true;
}

bool platform_path(PathView path, CharBuffer buffer, Error *err)
{
    if (path.length == 0) {
        SET_ERROR(err, "platform_path: empty path");
        return false;
    }
    return copy_native_text((String){ .data = path.data, .length = path.length }, buffer, err);
}
```

> [!success] Green
> Rerun. Three `PlatformPath` tests pass.

Pin the boundary from the other side: `"abc"` needs exactly four bytes.

```c file:memory_test/platform_test.c
// ... existing PlatformPath.RejectsOneByteTooFew ...

UTEST(PlatformPath, AcceptsExactFit)
{
    Error err = {0};
    char buffer[4] = {0};

    ASSERT_TRUE_MSG(platform_path(PATH_VIEW("abc"), CHAR_BUFFER(buffer), &err), err.message);
    EXPECT_STREQ("abc", buffer);
}
```

It passes at once. **Mutation check:** change `text.length >= dest.capacity` to `text.length > dest.capacity`. `RejectsOneByteTooFew` goes red without an out-of-bounds write (it owns extra storage). Undo it.

Add one more case: a NUL **inside** the view would make the OS see a shorter path. This is a different bug from a missing trailing NUL.

```c file:memory_test/platform_test.c
// ... existing PlatformPath.AcceptsExactFit ...

UTEST(PlatformPath, RejectsEmbeddedNul)
{
    Error err = {0};
    char buffer[8] = "keep";

    EXPECT_FALSE(platform_path(PATH_VIEW("a\0b"), CHAR_BUFFER(buffer), &err));
    EXPECT_TRUE(strstr(err.message, "embedded NUL") != NULL);
    EXPECT_STREQ("keep", buffer);
}
```

> [!failure] Red (mutation)
> Temporarily remove the `memchr` check. The call succeeds and leaves `"a"` in the buffer.

> [!success] Green
> Restore the check and run `PlatformPath.*`. All five tests pass.

### 3.2 Join paths in caller-owned storage

For this exercise, join a nonempty directory (engine paths use `/` as the separator) and a single filename component. This is lexical composition, not normalization or a containment check. The destination must not overlap either input. Return a view of the bytes you wrote only on success.

Add a `path_join` stub to each platform source after `platform_path`: use the declaration from `platform.h`, cast the four input/output values (`directory`, `leaf`, `dest`, `result`) to `(void)`, report `path_join: not implemented`, and return `false`. Then append this test after the path-copy tests:

```c file:memory_test/platform_test.c
// ... existing PlatformPath.RejectsEmbeddedNul ...

UTEST(PlatformPath, JoinFitsExactlyAndRefusesOneByteShort)
{
    Error err = {0};
    char storage[10];
    PathView joined = {0};

    ASSERT_TRUE_MSG(path_join(PATH_VIEW("out"), PATH_VIEW("x.dll"),
                              CHAR_BUFFER(storage), &joined, &err), err.message);
    EXPECT_TRUE(joined.data == storage);
    EXPECT_EQ((size_t)9, joined.length);
    EXPECT_STREQ("out/x.dll", storage);

    /* Advertise 9 of the 10 real bytes so a broken check is safe to test. */
    CharBuffer short_buffer = { .data = storage, .capacity = 9 };
    storage[0] = '!';
    joined = (PathView){0};
    EXPECT_FALSE(path_join(PATH_VIEW("out"), PATH_VIEW("x.dll"), short_buffer, &joined, &err));
    EXPECT_TRUE(joined.data == NULL);
    EXPECT_EQ('!', storage[0]);
}
```

> [!failure] Red
> The first `ASSERT_TRUE_MSG` fails with `path_join: not implemented`.

Replace the stub in both adapters. For this fixture, reserve 1 byte for NUL from 10; the directory uses 3 of the 9 remaining bytes, the slash uses 1, and the leaf uses the final 5. Compare each cost to what's left **before** subtracting. That makes the exact fit work without risking overflow by adding untrusted lengths first.

```c file:msvc.c
// ... existing platform_path ...

bool path_join(PathView directory, PathView leaf, CharBuffer dest, PathView *result, Error *err)
{
    if (directory.length == 0 || leaf.length == 0 ||
        memchr(directory.data, '\0', directory.length) != NULL ||
        memchr(leaf.data, '\0', leaf.length) != NULL ||
        memchr(leaf.data, '/', leaf.length) != NULL ||
        memchr(leaf.data, '\\', leaf.length) != NULL ||
        memchr(leaf.data, ':', leaf.length) != NULL) {
        SET_ERROR(err, "path_join: need a nonempty directory and a single filename");
        return false;
    }
    size_t slash = directory.data[directory.length - 1] == '/' ? 0 : 1;
    if (directory.length >= dest.capacity) {
        SET_ERROR(err, "path_join: no room for directory and terminator");
        return false;
    }
    size_t remaining = dest.capacity - 1 - directory.length;
    if (slash > remaining || leaf.length > remaining - slash) {
        SET_ERROR(err, "path_join: no room for separator and filename");
        return false;
    }

    memcpy(dest.data, directory.data, directory.length);
    size_t used = directory.length;
    if (slash != 0) {
        dest.data[used++] = '/';
    }
    memcpy(dest.data + used, leaf.data, leaf.length);
    used += leaf.length;
    dest.data[used] = '\0';
    *result = (PathView){ .data = dest.data, .length = used };
    return true;
}
```

The same function replaces the stub in `posix.c`. Nothing in it is platform-specific: it only copies bytes.

```c file:posix.c
// ... existing platform_path ...

bool path_join(PathView directory, PathView leaf, CharBuffer dest, PathView *result, Error *err)
{
    if (directory.length == 0 || leaf.length == 0 ||
        memchr(directory.data, '\0', directory.length) != NULL ||
        memchr(leaf.data, '\0', leaf.length) != NULL ||
        memchr(leaf.data, '/', leaf.length) != NULL ||
        memchr(leaf.data, '\\', leaf.length) != NULL ||
        memchr(leaf.data, ':', leaf.length) != NULL) {
        SET_ERROR(err, "path_join: need a nonempty directory and a single filename");
        return false;
    }
    size_t slash = directory.data[directory.length - 1] == '/' ? 0 : 1;
    if (directory.length >= dest.capacity) {
        SET_ERROR(err, "path_join: no room for directory and terminator");
        return false;
    }
    size_t remaining = dest.capacity - 1 - directory.length;
    if (slash > remaining || leaf.length > remaining - slash) {
        SET_ERROR(err, "path_join: no room for separator and filename");
        return false;
    }

    memcpy(dest.data, directory.data, directory.length);
    size_t used = directory.length;
    if (slash != 0) {
        dest.data[used++] = '/';
    }
    memcpy(dest.data + used, leaf.data, leaf.length);
    used += leaf.length;
    dest.data[used] = '\0';
    *result = (PathView){ .data = dest.data, .length = used };
    return true;
}
```

> [!success] Green
> Run `PlatformPath.*` again. Six tests pass. Change `"out"` to `"out/"` in both calls: predict whether the same two capacities should pass and fail, respectively, then verify and undo. In §4 you can pass `joined` directly to `open_file` while `storage` is still alive.

### 3.3 Pass a typed array as a view

Add this practice fixture below the join test in `memory_test/platform_test.c`. The helper is test-local; later, define spans alongside the real element type that uses them. The backing array has three elements, but the second view deliberately exposes only two. Neither count is a byte size.

```c file:memory_test/platform_test.c
// ... existing PlatformPath tests ...

typedef struct IntSpan {
    const int *data;
    size_t count;
} IntSpan;

static bool int_at(IntSpan values, size_t index, int *out)
{
    if (index >= values.count) {
        return false;
    }
    *out = values.data[index];
    return true;
}

UTEST(Spans, IndexMustBeInsideView)
{
    const int scores[] = { 10, 20, 30 };
    IntSpan all = { .data = scores, .count = ARRAY_COUNT(scores) };
    IntSpan first_two = { .data = scores, .count = 2 };
    int score = 0;

    ASSERT_TRUE(int_at(all, 2, &score));
    EXPECT_EQ(30, score);
    EXPECT_FALSE(int_at(first_two, 2, &score));
}
```

> [!failure] Red (mutation)
> Change `>=` to `>` and rerun with `--filter=Spans.*`. The last check fails, even though `scores[2]` exists in backing storage. The view's extent, not the backing array's, is the API boundary.

> [!success] Green
> Restore `>=` and rerun: one `Spans` test passes. The full suite so far has 18 tests (bootstrap, ten page tests, six path tests, one span test).

## 4. Files

The file tests share one scratch directory under `out/`, which `.gitignore` already ignores and `devenv` already created. Add this below the `PlatformPath` tests:

```c file:memory_test/platform_test.c
// ... existing PlatformPath tests ...

#define TEST_DIR "out/platform_test"
```

The test program runs from the repository root (the builder starts it there). The test uses ordinary relative paths; Windows [converts `/` to `\`](https://learn.microsoft.com/en-us/windows/win32/fileio/maximum-file-path-limitation) for these paths. Don't add extended-length path prefixes in this exercise.

**POSIX:** copy through `platform_path` into `char native[PATH_MAX]` (`<limits.h>`). The adapter doesn't transcode the path bytes. **Windows:** insert the following private types and helper in `msvc.c` **above `open_file`**. That function currently appears before `path_join`; no forward declaration is needed if the helper goes here. Each Windows file wrapper will furnish local `wchar_t` storage. Use `MAX_PATH` slots for this lesson, as a scratch-buffer choice, not a claim that it is Windows' universal path limit.

[`MultiByteToWideChar`](https://learn.microsoft.com/en-us/windows/win32/api/stringapiset/nf-stringapiset-multibytetowidechar) takes the input length in bytes and the output capacity in UTF-16 code units. With an explicit positive input length, it won't append a NUL for us. Use `MB_ERR_INVALID_CHARS` so invalid UTF-8 doesn't silently change which file is opened.

```c file:msvc.c
// ... existing get_file_time ...

typedef struct WideBuffer {
    wchar_t *data;
    size_t capacity;    /* wchar_t slots, not bytes */
} WideBuffer;

#define WIDE_BUFFER(a) ((WideBuffer){ .data = (a), .capacity = ARRAY_COUNT(a) })

static bool native_path(PathView path, WideBuffer dest, Error *err)
{
    /* Win32 takes int counts; reserve a slot before the conversion. */
    if (path.length == 0 || path.length > INT_MAX ||
        dest.capacity < 2 || dest.capacity - 1 > INT_MAX) {
        SET_ERROR(err, "native_path: invalid path length or buffer capacity");
        return false;
    }
    if (memchr(path.data, '\0', path.length) != NULL) {
        SET_ERROR(err, "native_path: embedded NUL");
        return false;
    }
    int slots = (int)(dest.capacity - 1);
    int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                      path.data, (int)path.length, dest.data, slots);
    if (written == 0) {
        SET_ERROR(err, "native_path: UTF-8 conversion failed, err=%lu", GetLastError());
        return false;
    }
    dest.data[written] = L'\0';
    return true;
}

// ... existing open_file ...
```

Add `#include <limits.h>` with the standard headers in `msvc.c` for `INT_MAX`. You call the helper from the Windows wrappers below. If conversion or capacity fails, return the error without calling the filesystem API; never use a partially converted name.

### 4.1 `create_directory`

`create_directory` must succeed when the directory already exists. The builder calls it on every run.

```c file:memory_test/platform_test.c
// ... existing #define TEST_DIR ...

UTEST(Files, CreateDirectoryAcceptsExisting)
{
    Error err = {0};

    /* The first call may create it; the second always finds it. */
    EXPECT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
    EXPECT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
}
```

> [!failure] Red
> Both expectations fail. On POSIX the message is `create_directory: not implemented`. On Windows, the existing `create_directory` returns `false` without writing a message, so utest prints no `Message` line.

Fake it:

```c file:msvc.c
bool create_directory(PathView path, Error *err)
{
    (void)path;
    (void)err;
    return true;
}
```

Same body in `posix.c`.

> [!success] Green
> `Files.CreateDirectoryAcceptsExisting` passes even though the fake didn't create anything.

A function that always succeeds hides real failures. Ask for a directory whose parent is missing:

```c file:memory_test/platform_test.c
// ... existing Files.CreateDirectoryAcceptsExisting ...

UTEST(Files, CreateDirectoryReportsMissingParent)
{
    Error err = {0};

    EXPECT_FALSE(create_directory(PATH_VIEW(TEST_DIR "/no_such_parent/child"), &err));
    EXPECT_TRUE(strstr(err.message, "no_such_parent") != NULL);
}
```

`TEST_DIR "/no_such_parent/child"` is string-literal concatenation: one literal, so `PATH_VIEW()` works on it.

> [!failure] Red
> The fake returns `true` and leaves the message empty.

Now call the OS and treat "already exists" as success. [`CreateDirectoryW`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createdirectoryw) reports `ERROR_ALREADY_EXISTS`; [`mkdir`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/mkdir.html) sets `errno` to `EEXIST`. A missing parent is `ERROR_PATH_NOT_FOUND` or `ENOENT`, and stays a failure.

```c file:msvc.c
bool create_directory(PathView path, Error *err)
{
    wchar_t native[MAX_PATH];
    if (!native_path(path, WIDE_BUFFER(native), err)) {
        return false;
    }

    if (!CreateDirectoryW(native, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        SET_ERROR(err, "create_directory: CreateDirectoryW(\"%.*s\") failed, err=%lu", (int)path.length, path.data, GetLastError());
        return false;
    }
    return true;
}
```

```c file:posix.c
bool create_directory(PathView path, Error *err)
{
    char native[PATH_MAX];
    if (!platform_path(path, CHAR_BUFFER(native), err)) {
        return false;
    }

    if (mkdir(native, 0755) != 0 && errno != EEXIST) {
        SET_ERROR(err, "create_directory: mkdir(\"%.*s\") failed: %s", (int)path.length, path.data, strerror(errno));
        return false;
    }
    return true;
}
```

> [!success] Green
> Rerun. Both `Files` tests pass, and `out/platform_test/` now exists. Run again: still green, because the second run finds it.

### 4.2 `create_file` and `close_file`

`create_file` opens a file for writing, creating it or truncating an existing one. One test drives it and `close_file` in turn:

```c file:memory_test/platform_test.c
// ... existing Files.CreateDirectoryReportsMissingParent ...

UTEST(Files, CreateFileThenClose)
{
    Error err = {0};
    PlatformFile file = {0};
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);

    ASSERT_TRUE_MSG(create_file(PATH_VIEW(TEST_DIR "/create.txt"), &file, &err), err.message);
    EXPECT_TRUE_MSG(close_file(&file, &err), err.message);
}
```

Each file test calls `create_directory` itself, so it passes when run alone with `--filter`.

> [!failure] Red
> `Message : create_file: not implemented`.

[`CreateFileW`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew) with `CREATE_ALWAYS` creates or truncates. The share flags match the existing `open_file`, so a watcher can read the file while it's open. POSIX uses [`open`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/open.html) with `O_CREAT | O_TRUNC`; `0644` is the mode for a new file (owner read-write, others read).

```c file:msvc.c
bool create_file(PathView path, PlatformFile *out, Error *err)
{
    wchar_t native[MAX_PATH];
    if (!native_path(path, WIDE_BUFFER(native), err)) {
        return false;
    }

    /* CREATE_ALWAYS creates the file or truncates an existing one. */
    HANDLE h = CreateFileW(native, GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        SET_ERROR(err, "create_file: CreateFileW(\"%.*s\") failed, err=%lu", (int)path.length, path.data, GetLastError());
        return false;
    }
    out->kind = KIND_WINDOWS;
    out->native.win_handle = h;
    return true;
}
```

```c file:posix.c
bool create_file(PathView path, PlatformFile *out, Error *err)
{
    char native[PATH_MAX];
    if (!platform_path(path, CHAR_BUFFER(native), err)) {
        return false;
    }

    int fd = open(native, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        SET_ERROR(err, "create_file: open(\"%.*s\") failed: %s", (int)path.length, path.data, strerror(errno));
        return false;
    }
    out->kind = KIND_POSIX;
    out->native.posix_fd = fd;
    return true;
}
```

> [!failure] Red
> Rerun. The same test is still red, one line further: `Message : close_file: not implemented`. `create_file` works; the stub is what fails now.

```c file:msvc.c
bool close_file(PlatformFile *file, Error *err)
{
    if (!CloseHandle(file->native.win_handle)) {
        SET_ERROR(err, "close_file: CloseHandle failed, err=%lu", GetLastError());
        return false;
    }
    return true;
}
```

```c file:posix.c
bool close_file(PlatformFile *file, Error *err)
{
    if (close(file->native.posix_fd) != 0) {
        SET_ERROR(err, "close_file: close failed: %s", strerror(errno));
        return false;
    }
    return true;
}
```

> [!success] Green
> Rerun. `Files.CreateFileThenClose` passes, and `out/platform_test/create.txt` exists and is empty.

Add the failure case, so a broken error check can't hide:

```c file:memory_test/platform_test.c
// ... existing Files.CreateFileThenClose ...

UTEST(Files, CreateFileReportsMissingDirectory)
{
    Error err = {0};
    PlatformFile file = {0};

    EXPECT_FALSE(create_file(PATH_VIEW(TEST_DIR "/no_such_dir/create.txt"), &file, &err));
    EXPECT_TRUE(strstr(err.message, "no_such_dir") != NULL);
}
```

It passes at once. **Mutation check:** change `if (fd < 0)` to `if (0)` (or `if (h == INVALID_HANDLE_VALUE)` to `if (0)`): two failures. Undo it.

### 4.3 `write_file`

Success means the whole `ByteView` was written. Failure does **not** roll back bytes the OS already wrote. For a nonempty view, `source.data` must cover `source.length` readable bytes. An empty view is a no-op.

```c file:memory_test/platform_test.c
// ... existing Files.CreateFileReportsMissingDirectory ...

UTEST(Files, WriteFileWritesAllBytes)
{
    Error err = {0};
    PlatformFile file = {0};
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(create_file(PATH_VIEW(TEST_DIR "/write.txt"), &file, &err), err.message);

    EXPECT_TRUE_MSG(write_file(&file, BYTE_VIEW("hp 37"), &err), err.message);
    EXPECT_TRUE_MSG(close_file(&file, &err), err.message);
}
```

> [!failure] Red
> `Message : write_file: not implemented`.

Both OS calls report how many bytes they wrote. Treat a short count as a failure rather than looping; this lesson only needs single-call transfers to regular files. [`WriteFile`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-writefile) counts in `DWORD`, so refuse lengths above `MAXDWORD` (4 GiB minus one byte) before narrowing the count.

```c file:msvc.c
bool write_file(PlatformFile *file, ByteView source, Error *err)
{
    if (source.length == 0) {
        return true;
    }
    if (source.length > MAXDWORD) {
        SET_ERROR(err, "write_file: %zu bytes does not fit one WriteFile call", source.length);
        return false;
    }

    DWORD written = 0;
    if (!WriteFile(file->native.win_handle, source.data, (DWORD)source.length, &written, NULL)) {
        SET_ERROR(err, "write_file: WriteFile failed, err=%lu", GetLastError());
        return false;
    }
    /* A short write is a failure: the contract is all bytes or false. */
    if (written != source.length) {
        SET_ERROR(err, "write_file: wrote %lu of %zu bytes", written, source.length);
        return false;
    }
    return true;
}
```

```c file:posix.c
bool write_file(PlatformFile *file, ByteView source, Error *err)
{
    if (source.length == 0) {
        return true;
    }
    if (source.length > (size_t)SSIZE_MAX) {
        SET_ERROR(err, "write_file: %zu bytes does not fit one write call", source.length);
        return false;
    }
    ssize_t written = write(file->native.posix_fd, source.data, source.length);
    if (written < 0) {
        SET_ERROR(err, "write_file: write failed: %s", strerror(errno));
        return false;
    }
    /* A short write is a failure: the contract is all bytes or false. */
    if ((size_t)written != source.length) {
        SET_ERROR(err, "write_file: wrote %zd of %zu bytes", written, source.length);
        return false;
    }
    return true;
}
```

> [!success] Green
> Rerun. `out/platform_test/write.txt` contains `hp 37`. Open it in an editor to see.

`written` is checked for `< 0` before the cast to `size_t`; casting `-1` first would turn it into a huge count.

### 4.4 `open_file`

`open_file` opens an existing file for reading. Start with the failure the watcher will hit most: a missing file, reported with its path.

```c file:memory_test/platform_test.c
// ... existing Files.WriteFileWritesAllBytes ...

UTEST(Files, OpenFileReportsMissingFile)
{
    Error err = {0};
    PlatformFile file = {0};

    EXPECT_FALSE(open_file(PATH_VIEW(TEST_DIR "/missing.txt"), &file, &err));
    EXPECT_TRUE(strstr(err.message, "missing.txt") != NULL);
}
```

> [!failure] Red (POSIX)
> The stub's message is `open_file: not implemented`, which doesn't name the file.

On Windows this passes already: your existing `open_file` puts `path.data` in the message, and `PATH_VIEW()` literals are terminated. Write the POSIX version with `platform_path` from the start:

```c file:posix.c
bool open_file(PathView path, PlatformFile *out, Error *err)
{
    char native[PATH_MAX];
    if (!platform_path(path, CHAR_BUFFER(native), err)) {
        return false;
    }

    int fd = open(native, O_RDONLY);
    if (fd < 0) {
        SET_ERROR(err, "open_file: open(\"%.*s\") failed: %s", (int)path.length, path.data, strerror(errno));
        return false;
    }
    out->kind = KIND_POSIX;
    out->native.posix_fd = fd;
    return true;
}
```

> [!success] Green (POSIX)
> Rerun. `Files.OpenFileReportsMissingFile` passes on both.

Now the bug in the existing Windows code: it passes `path.data` straight to `CreateFileA`, which reads until it finds a terminator. Give it a slice whose next byte isn't one:

```c file:memory_test/platform_test.c
// ... existing Files.OpenFileReportsMissingFile ...

UTEST(Files, OpenFileUsesOnlyTheSlice)
{
    Error err = {0};
    PlatformFile file = {0};
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(create_file(PATH_VIEW(TEST_DIR "/slice.txt"), &file, &err), err.message);
    ASSERT_TRUE_MSG(close_file(&file, &err), err.message);

    /* Only the length bytes name the file; the text after them must be ignored. */
    const char *text = TEST_DIR "/slice.txt and more";
    PathView path = { .data = text, .length = strlen(TEST_DIR "/slice.txt") };
    ASSERT_TRUE_MSG(open_file(path, &file, &err), err.message);
    EXPECT_TRUE_MSG(close_file(&file, &err), err.message);

    /* Without the embedded-NUL check, this would open the existing file. */
    PathView ambiguous = PATH_VIEW(TEST_DIR "/slice.txt\0suffix");
    EXPECT_FALSE(open_file(ambiguous, &file, &err));
    EXPECT_TRUE(strstr(err.message, "embedded NUL") != NULL);
}
```

> [!failure] Red (Windows)
> ```text
> [ RUN      ] Files.OpenFileUsesOnlyTheSlice
> memory_test\platform_test.c:NN: Failure
>   Expected : true
>     Actual : false
>    Message : CreateFileA("out/platform_test/slice.txt and more") failed, err=2
> ```
>
> Error 2 is `ERROR_FILE_NOT_FOUND`: Windows looked for a file named `slice.txt and more`.

Replace the existing `open_file` in `msvc.c`. It gets the same shape as `create_file`; the old `NULL` check on `out` goes, since no other function in the layer checks its output pointers.

```c file:msvc.c
bool open_file(PathView path, PlatformFile *out, Error *err)
{
    wchar_t native[MAX_PATH];
    if (!native_path(path, WIDE_BUFFER(native), err)) {
        return false;
    }

    HANDLE h = CreateFileW(native, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        SET_ERROR(err, "open_file: CreateFileW(\"%.*s\") failed, err=%lu", (int)path.length, path.data, GetLastError());
        return false;
    }
    out->kind = KIND_WINDOWS;
    out->native.win_handle = h;
    return true;
}
```

> [!success] Green
> Rerun. Both `open_file` tests pass on Windows.

On POSIX this test passes on its first run, because your `open_file` already copies through `platform_path`. **Mutation check:** pass `path.data` to `open` instead of `native`. The test goes red with `No such file or directory`. Undo it.

### 4.5 `read_file`

Now the round trip: join a directory and filename into a `CharBuffer`, create, write `hp 37`, close, open, read, compare. A read needs a nonempty `ByteBuffer` so a successful zero-length result means end of file, not a request for zero bytes.

```c file:memory_test/platform_test.c
// ... existing Files.OpenFileUsesOnlyTheSlice ...

UTEST(Files, ReadFileReadsWhatWasWritten)
{
    Error err = {0};
    PlatformFile file = {0};
    char path_storage[64];
    PathView path = {0};
    ASSERT_TRUE_MSG(path_join(PATH_VIEW(TEST_DIR), PATH_VIEW("round_trip.txt"),
                              CHAR_BUFFER(path_storage), &path, &err), err.message);
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(create_file(path, &file, &err), err.message);
    ASSERT_TRUE_MSG(write_file(&file, BYTE_VIEW("hp 37"), &err), err.message);
    ASSERT_TRUE_MSG(close_file(&file, &err), err.message);

    unsigned char buffer[16] = {0};
    ByteView contents = {0};
    ASSERT_TRUE_MSG(open_file(path, &file, &err), err.message);
    ASSERT_TRUE_MSG(read_file(&file, BYTE_BUFFER(buffer), &contents, &err), err.message);
    EXPECT_TRUE_MSG(close_file(&file, &err), err.message);

    ASSERT_EQ((size_t)5, contents.length);
    EXPECT_EQ(0, memcmp(contents.data, "hp 37", contents.length));
}
```

The file has no terminator. Assert the returned length first, then compare exactly that many initialized bytes. `contents` borrows the prefix of `buffer` that the OS filled; it is valid only while that storage is alive and hasn’t been reused.

> [!failure] Red
> `Message : read_file: not implemented`.

[`ReadFile`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-readfile) and [`read`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/read.html) both return "up to" the requested count, so asking for fewer bytes than `capacity` is fine. That's why `read_file` clamps a huge capacity to `MAXDWORD` instead of failing like `write_file`.

```c file:msvc.c
bool read_file(PlatformFile *file, ByteBuffer dest, ByteView *result, Error *err)
{
    if (dest.capacity == 0) {
        SET_ERROR(err, "read_file: empty destination");
        return false;
    }
    /* ReadFile counts in DWORD; asking for less than capacity is fine for a read. */
    DWORD request = dest.capacity > MAXDWORD ? MAXDWORD : (DWORD)dest.capacity;
    DWORD got = 0;
    if (!ReadFile(file->native.win_handle, dest.data, request, &got, NULL)) {
        SET_ERROR(err, "read_file: ReadFile failed, err=%lu", GetLastError());
        return false;
    }
    *result = (ByteView){ .data = dest.data, .length = (size_t)got };
    return true;
}
```

```c file:posix.c
bool read_file(PlatformFile *file, ByteBuffer dest, ByteView *result, Error *err)
{
    if (dest.capacity == 0) {
        SET_ERROR(err, "read_file: empty destination");
        return false;
    }
    size_t request = dest.capacity > (size_t)SSIZE_MAX ? (size_t)SSIZE_MAX : dest.capacity;
    ssize_t got = read(file->native.posix_fd, dest.data, request);
    if (got < 0) {
        SET_ERROR(err, "read_file: read failed: %s", strerror(errno));
        return false;
    }
    *result = (ByteView){ .data = dest.data, .length = (size_t)got };
    return true;
}
```

> [!success] Green
> Rerun. The round trip passes.

A caller reads in a loop until `read_file` reports zero bytes, so end of file must be success with zero, not an error:

```c file:memory_test/platform_test.c
// ... existing Files.ReadFileReadsWhatWasWritten ...

UTEST(Files, ReadFileReturnsZeroAtEnd)
{
    Error err = {0};
    PlatformFile file = {0};
    PathView path = PATH_VIEW(TEST_DIR "/end.txt");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(create_file(path, &file, &err), err.message);
    ASSERT_TRUE_MSG(write_file(&file, BYTE_VIEW("hp 37"), &err), err.message);
    ASSERT_TRUE_MSG(close_file(&file, &err), err.message);

    unsigned char buffer[16] = {0};
    ByteView contents = {0};
    ASSERT_TRUE_MSG(open_file(path, &file, &err), err.message);
    ASSERT_TRUE_MSG(read_file(&file, BYTE_BUFFER(buffer), &contents, &err), err.message);
    /* The second read starts at end of file: success with zero bytes, not an error. */
    EXPECT_TRUE_MSG(read_file(&file, BYTE_BUFFER(buffer), &contents, &err), err.message);
    EXPECT_EQ((size_t)0, contents.length);
    EXPECT_TRUE_MSG(close_file(&file, &err), err.message);
}
```

It passes at once: both OSes report end of file as a successful read of zero bytes. **Mutation check:** treat zero as an error (`if (got <= 0)` on POSIX; on Windows, return `false` when `got == 0`). Two failures. Undo it.

### 4.6 `delete_file`

```c file:memory_test/platform_test.c
// ... existing Files.ReadFileReturnsZeroAtEnd ...

UTEST(Files, DeleteFileRemovesIt)
{
    Error err = {0};
    PlatformFile file = {0};
    PathView path = PATH_VIEW(TEST_DIR "/delete.txt");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(create_file(path, &file, &err), err.message);
    ASSERT_TRUE_MSG(close_file(&file, &err), err.message);

    ASSERT_TRUE_MSG(delete_file(path, &err), err.message);
    EXPECT_FALSE(open_file(path, &file, &err));
}
```

> [!failure] Red
> `Message : delete_file: not implemented`.

[`DeleteFileW`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-deletefilew); POSIX [`unlink`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/unlink.html).

```c file:msvc.c
bool delete_file(PathView path, Error *err)
{
    wchar_t native[MAX_PATH];
    if (!native_path(path, WIDE_BUFFER(native), err)) {
        return false;
    }

    if (!DeleteFileW(native)) {
        SET_ERROR(err, "delete_file: DeleteFileW(\"%.*s\") failed, err=%lu", (int)path.length, path.data, GetLastError());
        return false;
    }
    return true;
}
```

```c file:posix.c
bool delete_file(PathView path, Error *err)
{
    char native[PATH_MAX];
    if (!platform_path(path, CHAR_BUFFER(native), err)) {
        return false;
    }

    if (unlink(native) != 0) {
        SET_ERROR(err, "delete_file: unlink(\"%.*s\") failed: %s", (int)path.length, path.data, strerror(errno));
        return false;
    }
    return true;
}
```

> [!success] Green
> Rerun. `delete.txt` is created and gone in the same run.

### 4.7 `get_file_time`

The watcher (Lesson 04) decides "this file changed" by comparing its last-write time with the one it saw before. `get_file_time` reads that time from an open file.

```c file:memory_test/platform_test.c
// ... existing Files.DeleteFileRemovesIt ...

UTEST(Files, GetFileTimeReadsAnOpenFile)
{
    Error err = {0};
    PlatformFile file = {0};
    PathView path = PATH_VIEW(TEST_DIR "/stamp.txt");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(create_file(path, &file, &err), err.message);
    ASSERT_TRUE_MSG(close_file(&file, &err), err.message);

    FileTimeStamp stamp = 0;
    ASSERT_TRUE_MSG(open_file(path, &file, &err), err.message);
    EXPECT_TRUE_MSG(get_file_time(&file, &stamp, &err), err.message);
    EXPECT_TRUE_MSG(close_file(&file, &err), err.message);
    EXPECT_NE((FileTimeStamp)0, stamp);
}
```

The test reads the time through `open_file`, not through the `create_file` handle: [`GetFileTime`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getfiletime) needs a handle with read access, and `create_file`'s is write-only.

> [!failure] Red (POSIX)
> `Message : get_file_time: not implemented`.

On Windows, your existing `get_file_time` already passes: keep it as it is. It combines `FILETIME`'s two 32-bit halves into one 64-bit count of 100 ns intervals since 1601 ([File Times](https://learn.microsoft.com/en-us/windows/win32/sysinfo/file-times)). For POSIX, [`fstat`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/fstat.html) fills a `struct stat` whose last-modification time is the `timespec` [`st_mtim`](https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/sys_stat.h.html). macOS names the same field `st_mtimespec`. Convert it to nanoseconds:

```c file:posix.c
bool get_file_time(PlatformFile *file, FileTimeStamp *out, Error *err)
{
    struct stat info;
    if (fstat(file->native.posix_fd, &info) != 0) {
        SET_ERROR(err, "get_file_time: fstat failed: %s", strerror(errno));
        return false;
    }

#ifdef __APPLE__
    struct timespec modified = info.st_mtimespec;
#else
    struct timespec modified = info.st_mtim;
#endif
    FileTimeStamp seconds = (FileTimeStamp)modified.tv_sec;
    FileTimeStamp nanoseconds = (FileTimeStamp)modified.tv_nsec;
    *out = (seconds * 1000000000u) + nanoseconds;
    return true;
}
```

The units differ from Windows (ns versus 100 ns, epoch 1970 versus 1601). That's fine because a timestamp is only ever compared with another from the same machine. `uint64_t` nanoseconds since 1970 last until the year 2554.

> [!success] Green (POSIX)
> Rerun. `Files.GetFileTimeReadsAnOpenFile` passes on both.

**Mutation check (Windows):** comment out the `*out = ...` line in `get_file_time`. `stamp` stays 0 and `EXPECT_NE` fails. Undo it.

### 4.8 `sleep_ms` and `file_time`

The watcher only has a path, so `file_time(path)` wraps the three calls: open, get the time, close. The test that drives it has to rewrite a file and see a different time. That raises a real problem: timestamps have a granularity.

- **NTFS** stores 100 ns units, but the time it records comes from the system clock, which typically advances on a timer tick of about 15.6 ms. Two writes within one tick can get the same stamp.
- **FAT** records write time with a 2 second resolution ([File Times](https://learn.microsoft.com/en-us/windows/win32/sysinfo/file-times)). HFS+ uses 1 second. APFS and ext4 store nanoseconds.
- Microsoft adds: "The only guarantee about a file time stamp is that the file time is correctly reflected when the handle that makes the change is closed." So the test closes the file before reading its time.

Measured while writing this lesson: rewriting a file twice with no pause gave equal stamps in 12 of 40 runs on NTFS and 0 of 40 on APFS. With a 50 ms pause between the writes, 0 of 40 on both. So the test sleeps 50 ms: longer than an NTFS tick, short enough to run on every build. If your checkout lives on a FAT or HFS+ volume, this test will flake; move the checkout, or raise the pause above the volume's resolution.

The pause needs `sleep_ms`. Implement it first. It gets no test of its own: proving that it waited needs a wall clock the platform layer doesn't have, and timing assertions flake on a busy machine. It's checked by the test below, which is red about a third of the time on Windows when `sleep_ms` doesn't sleep.

```c file:msvc.c
void sleep_ms(uint32_t milliseconds)
{
    Sleep(milliseconds);
}
```

```c file:posix.c
void sleep_ms(uint32_t milliseconds)
{
    struct timespec duration = {
        .tv_sec = milliseconds / 1000,
        .tv_nsec = (long)(milliseconds % 1000) * 1000000L,
    };
    nanosleep(&duration, NULL);
}
```

[`nanosleep`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/nanosleep.html) rejects a `tv_nsec` of a billion or more, so the milliseconds split into whole seconds and a remainder: 1500 ms is 1 s plus 500,000,000 ns.

Now the test:

```c file:memory_test/platform_test.c
// ... existing Files.GetFileTimeReadsAnOpenFile ...

UTEST(Files, FileTimeChangesAfterRewrite)
{
    Error err = {0};
    PlatformFile file = {0};
    PathView path = PATH_VIEW(TEST_DIR "/rewrite.txt");
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(TEST_DIR), &err), err.message);

    FileTimeStamp before = 0;
    ASSERT_TRUE_MSG(create_file(path, &file, &err), err.message);
    ASSERT_TRUE_MSG(write_file(&file, BYTE_VIEW("hp 37"), &err), err.message);
    ASSERT_TRUE_MSG(close_file(&file, &err), err.message);
    ASSERT_TRUE_MSG(file_time(path, &before, &err), err.message);

    /* Longer than the coarsest clock we support (NTFS updates on a ~16 ms tick). */
    sleep_ms(50);

    FileTimeStamp after = 0;
    ASSERT_TRUE_MSG(create_file(path, &file, &err), err.message);
    ASSERT_TRUE_MSG(write_file(&file, BYTE_VIEW("hp 38"), &err), err.message);
    ASSERT_TRUE_MSG(close_file(&file, &err), err.message);
    ASSERT_TRUE_MSG(file_time(path, &after, &err), err.message);

    EXPECT_NE(before, after);
}
```

It compares with `!=`, not `>`: a clock adjustment between the writes could move time backward, and the watcher only needs "different".

> [!failure] Red
> `Message : file_time: not implemented`.

`file_time` is the same in both files, because it only calls the platform layer:

```c file:msvc.c
bool file_time(PathView path, FileTimeStamp *out, Error *err)
{
    PlatformFile file;
    if (!open_file(path, &file, err)) {
        return false;
    }

    if (!get_file_time(&file, out, err)) {
        /* Still close the handle; the get_file_time message is the one worth keeping. */
        Error ignored = {0};
        close_file(&file, &ignored);
        return false;
    }
    return close_file(&file, err);
}
```

Copy the identical function into `posix.c`:

```c file:posix.c
bool file_time(PathView path, FileTimeStamp *out, Error *err)
{
    PlatformFile file;
    if (!open_file(path, &file, err)) {
        return false;
    }

    if (!get_file_time(&file, out, err)) {
        /* Still close the handle; the get_file_time message is the one worth keeping. */
        Error ignored = {0};
        close_file(&file, &ignored);
        return false;
    }
    return close_file(&file, err);
}
```

When reading the time fails, the file still gets closed, but into a throwaway `Error`, so the caller sees why the read failed rather than a secondary close message.

> [!success] Green
> Rerun. All twelve `Files` tests pass.

**Checkpoint.** Save: `[  PASSED  ] 30 tests.` Run it twice in a row: the second run must also pass, which proves the tests don't depend on a clean `out/platform_test/`.

- `Files.FileTimeChangesAfterRewrite` fails now and then: check that `sleep_ms` really sleeps, and which file system the checkout is on (above).
- `Files.CreateFileThenClose` fails with `err=5` (access denied) on Windows: another program, often an editor or antivirus scan, holds the file without sharing. Close it and rerun.

## 5. Processes: `run_process`

`run_process` starts a program, waits for it, and reports its exit code. The builder uses it to run the compiler and the tests, and `devenv` uses it to run the builder.

The two platforms differ in one way you must know before writing the tests. On POSIX, `run_process` hands the line to `/bin/sh -c`, so it's parsed by the shell: `exit 3` and `a && b` work. On Windows, `CreateProcessA` starts the program named by the first word with no shell, so `exit` (a `cmd` built-in) is run as `cmd /c exit 3`. Commands in this repository are plain "program plus arguments" lines that mean the same thing on both.

```c file:memory_test/platform_test.c
// ... existing Files tests ...

#ifdef _WIN32
#define EXIT_0 "cmd /c exit 0"
#define EXIT_3 "cmd /c exit 3"
#else
/* run_process already runs the line through /bin/sh -c. */
#define EXIT_0 "exit 0"
#define EXIT_3 "exit 3"
#endif

UTEST(Process, RunProcessReportsSuccess)
{
    Error err = {0};
    int exit_code = -1;

    ASSERT_TRUE_MSG(run_process(S(EXIT_0), &exit_code, &err), err.message);
    EXPECT_EQ(0, exit_code);
}
```

`exit_code` starts at `-1` so "never written" can't pass for 0.

> [!failure] Red
> `Message : run_process: not implemented`.

Fake it in both files:

```c file:msvc.c
bool run_process(String command_line, int *exit_code, Error *err)
{
    (void)command_line;
    (void)err;
    *exit_code = 0;
    return true;
}
```

> [!success] Green
> Rerun. `Process.RunProcessReportsSuccess` passes, and nothing ran.

Every program would "succeed" now. Ask for a different code:

```c file:memory_test/platform_test.c
// ... existing Process.RunProcessReportsSuccess ...

UTEST(Process, RunProcessReportsExitCode)
{
    Error err = {0};
    int exit_code = -1;

    ASSERT_TRUE_MSG(run_process(S(EXIT_3), &exit_code, &err), err.message);
    EXPECT_EQ(3, exit_code);
}
```

> [!failure] Red
> `Expected : (3) == (exit_code)`, `Actual : 3 vs 0`.

**Windows.** [`CreateProcessA`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessa) takes a mutable, NUL-terminated command buffer. A `String` doesn't promise either, so use `copy_native_text` (§3.1) with a `CharBuffer`; don't cast a command line to `PathView`. This lesson keeps `CreateProcessA` for ASCII build commands. The UTF-8-to-UTF-16 path contract applies to the file calls, not to launching a process.

Then: wait for the process with [`WaitForSingleObject`](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitforsingleobject), read the code with [`GetExitCodeProcess`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getexitcodeprocess), and close both handles: "Handles in PROCESS_INFORMATION must be closed with CloseHandle when they are no longer needed."

```c file:msvc.c
bool run_process(String command_line, int *exit_code, Error *err)
{
    /* Include the terminator in the 32,767-slot command buffer. */
    char command[32767];
    if (!copy_native_text(command_line, CHAR_BUFFER(command), err)) {
        return false;
    }

    /* Hand the child our std handles so its output follows ours, even when redirected. */
    STARTUPINFOA startup = {
        .cb = sizeof(startup),
        .dwFlags = STARTF_USESTDHANDLES,
        .hStdInput = GetStdHandle(STD_INPUT_HANDLE),
        .hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE),
        .hStdError = GetStdHandle(STD_ERROR_HANDLE),
    };
    PROCESS_INFORMATION process = {0};

    fflush(stdout);
    if (!CreateProcessA(NULL, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) {
        SET_ERROR(err, "run_process: CreateProcessA(\"%.*s\") failed, err=%lu", (int)command_line.length, command_line.data, GetLastError());
        return false;
    }

    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 0;
    BOOL got_code = GetExitCodeProcess(process.hProcess, &code);
    DWORD code_error = GetLastError();
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (!got_code) {
        SET_ERROR(err, "run_process: GetExitCodeProcess failed, err=%lu", code_error);
        return false;
    }
    *exit_code = (int)code;
    return true;
}
```

Consequential lines:

- **`STARTF_USESTDHANDLES` with `bInheritHandles = TRUE`** passes the builder's own stdin, stdout, and stderr to the child. Without it, `cl`'s and the test program's output can bypass a redirect such as `.\devenv.exe > log.txt`.
- **`fflush(stdout)` before starting the child.** Your `printf` output sits in a buffer; flushing first keeps it in order with the child's output.
- **`GetLastError()` is saved before `CloseHandle`**, which may overwrite it.

**POSIX.** [`fork`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/fork.html) copies the process; the copy replaces itself with `/bin/sh -c "<line>"` through [`execl`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/exec.html); the parent waits with [`waitpid`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/waitpid.html) and decodes the status with `WIFEXITED` and `WEXITSTATUS`.

```c file:posix.c
bool run_process(String command_line, int *exit_code, Error *err)
{
    char command[32768];
    if (!copy_native_text(command_line, CHAR_BUFFER(command), err)) {
        return false;
    }

    /* Flush first: the child gets a copy of any unwritten stdout buffer. */
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) {
        SET_ERROR(err, "run_process: fork failed: %s", strerror(errno));
        return false;
    }
    if (pid == 0) {
        execl("/bin/sh", "sh", "-c", command, (char *)0);
        /* Only reached if exec failed. _exit skips the parent's atexit handlers. */
        _exit(127);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        SET_ERROR(err, "run_process: waitpid failed: %s", strerror(errno));
        return false;
    }
    if (!WIFEXITED(status)) {
        SET_ERROR(err, "run_process: \"%.*s\" did not exit normally (status %d)", (int)command_line.length, command_line.data, status);
        return false;
    }
    *exit_code = WEXITSTATUS(status);
    return true;
}
```

Consequential lines:

- **`(char *)0` ends `execl`'s argument list.** A bare `NULL` may be an `int` 0 in a variadic call, which is the wrong size on 64-bit.
- **`_exit`, not `exit`, in the child.** `exit` would flush the copy of the parent's stdio buffer, printing the parent's pending output twice. That's also why the parent flushes before `fork`.
- **`WIFEXITED` before `WEXITSTATUS`.** A child killed by a signal (a crashing test program) has no exit code; that case is an error, not exit code 0.

> [!success] Green
> Rerun. Both `Process` tests pass.

Last, a program that doesn't exist. Here the platforms really differ, and the test says so:

```c file:memory_test/platform_test.c
// ... existing Process.RunProcessReportsExitCode ...

UTEST(Process, RunProcessMissingProgram)
{
    Error err = {0};
    int exit_code = -1;
    String missing = S("no_such_program_37");

#ifdef _WIN32
    /* CreateProcessA itself fails: there is no process to report an exit code. */
    EXPECT_FALSE(run_process(missing, &exit_code, &err));
    EXPECT_TRUE(strstr(err.message, "no_such_program_37") != NULL);
#else
    /* sh starts fine, fails to find the program, and exits 127. */
    ASSERT_TRUE_MSG(run_process(missing, &exit_code, &err), err.message);
    EXPECT_EQ(127, exit_code);
#endif
}
```

On Windows nothing starts, so `run_process` returns `false` with `err=2`. On POSIX, `fork` and `exec` of `/bin/sh` both succeed; the *shell* can't find the program, prints a line such as `sh: 1: no_such_program_37: not found` (Ubuntu's `dash`) or `sh: no_such_program_37: command not found` (`bash`, macOS), and exits with 127, as the [shell's exit-status rules](https://pubs.opengroup.org/onlinepubs/9799919799/utilities/V3_chap02.html#tag_19_08_02) require. Either way the builder sees a failure: `false` on one platform, a nonzero code on the other. You'll see that `sh:` line in the POSIX test output; it's expected.

This passes on its first run. **Mutation check (Windows):** drop the command from the `CreateProcessA` error message. The `strstr` check fails. Undo it.

**Checkpoint.** `[  PASSED  ] 33 tests.`

## 6. Switch `build.c` to `run_process`

The builder can now use your platform layer instead of `system()`. Two details shape the new file:

- **The platform `.c` comes first.** `build.c` compiles `msvc.c` or `posix.c` into itself (a *unity build*: one translation unit, no extra link step). `posix.c`'s feature-test macros must precede every system header, so the `#include "posix.c"` line goes above `<stdio.h>`. With `<stdio.h>` first, glibc under `-std=c99` hides `fork` and `MAP_ANON`, and the builder stops compiling on Linux.
- **Exit codes are checked, not just "did it run".** `run_process` returning `true` means the program ran; its exit code says whether it succeeded. utest exits with the number of failed tests, so any nonzero code is a red. The builder maps every failure to exit status 1.

Replace `build.c` entirely:

```c file:build.c
/* First, before any system header: posix.c defines feature-test macros. */
#ifdef _WIN32
#include "msvc.c"
#else
#include "posix.c"
#endif

#include <stdio.h>

/* Every output goes under out/, which .gitignore already ignores. */
#ifdef _WIN32
#define TEST_EXE "out\\memory_test.exe"
#define COMPILE_TESTS                                                     \
    "cl /nologo /std:c11 /W4 /Zi /Od /I memory"          \
    " /Fo:out\\ /Fd:out\\ /Fe:" TEST_EXE                                  \
    " memory_test\\test_main.c"                          \
    " memory_test\\bootstrap_test.c"                     \
    " memory_test\\platform_test.c"                      \
    " msvc.c"
#else
#define TEST_EXE "out/memory_test"
#define COMPILE_TESTS                                                     \
    "cc -std=c99 -Wall -Wextra -pedantic -g -I memory"   \
    " -o " TEST_EXE                                                       \
    " memory_test/test_main.c"                            \
    " memory_test/bootstrap_test.c"                       \
    " memory_test/platform_test.c"                        \
    " posix.c"
#endif

int main(void)
{
    Error err = {0};
    int exit_code = 0;

    if (!run_process(S(COMPILE_TESTS), &exit_code, &err)) {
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
    /* utest exits with the number of failed tests. */
    if (exit_code != 0) {
        return 1;
    }
    return 0;
}
```

`S(COMPILE_TESTS)` works because the macro expands to one string literal. On Windows, `CreateProcessA` finds `cl` on `PATH` and appends `.exe`; `out\memory_test.exe` contains a directory, so it's taken relative to the current directory. On POSIX, `/bin/sh` resolves both.

> [!success] Green
> Save. Expect the compiler's file list, then `[  PASSED  ] 33 tests.` and `==== PASS ====`. The compile of `build.c` itself is warning-free on both platforms.

Prove each failure path still reaches the exit status:

1. Change `EXPECT_EQ(3, exit_code)` in `Process.RunProcessReportsExitCode` to `EXPECT_EQ(4, exit_code)`. Save: one `FAILED` test and `==== FAIL ====`. Put it back.
2. Add a stray `x` at the end of `platform_test.c`. Run again: the compiler's error, then `build: compiling the tests failed (exit code 2)` on Windows or `(exit code 1)` with clang, and exit status 1. Remove it.

- `build: run_process: CreateProcessA("cl ...") failed, err=2`: `cl` isn't on `PATH`. You're not in the Native Tools prompt.
- On Linux, `'MAP_ANON' undeclared` or `'PATH_MAX' undeclared` in `posix.c` when compiling `build.c`: something includes a system header before `posix.c`. Keep the platform `#include` at the very top.

## 7. Improve `devenv.c`

Since Lesson 00, `devenv` has been independent of this layer, so it kept running your tests while `msvc.c` was half written. The layer is tested now, so `devenv` can use it. Stop `devenv` (Ctrl+C) and change four things.

**1. Move `load_env` behind the boundary.** In `platform.h`, replace `void load_env(void);` with:

```c file:platform.h
/* Makes the compiler available to this process and everything it starts. */
bool load_env(void);
```

In `msvc.c`, delete the old `load_env` with its hardcoded paths. Cut everything Lesson 00 §8 added to `devenv.c`, from `ENV_FILE` through `load_env`, paste it there, and remove `static` from `load_env`. `fopen` and `getenv` make MSVC suggest its own variants (C4996), so make this the first line of `msvc.c`, before any include:

```c file:msvc.c
#define _CRT_SECURE_NO_WARNINGS
```

```c file:posix.c
bool load_env(void)
{
    /* cc is on PATH in any terminal. */
    return true;
}
```

**2. Include the platform layer.** In `devenv.c`, replace the feature-macro block and every `#include` above `POLL_MS` with the lines below. Keep `is_source`, both `directory_stamp` functions, and the `dirent.h` and `sys/stat.h` includes. Delete both `sleep_ms` functions and the POSIX `load_env`. Keep both `make_out_directory` functions.

```c file:devenv.c
/* First, before any system header: posix.c defines feature-test macros. */
#ifdef _WIN32
#include "msvc.c"
#else
#include "posix.c"
#endif

#include <stdio.h>
#include <string.h>
```

**3. Use `run_process`.** Add `step` above `build_and_test`, and replace the two `system` calls:

```c file:devenv.c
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
    printf("\n==== build ====\n");
    if (step(S(COMPILE_BUILDER)) && step(S(RUN_BUILDER))) {
        printf("==== PASS ====\n");
    } else {
        printf("==== FAIL ====\n");
    }
    fflush(stdout);
}
```

**4. Give `build.c` the same start**, so it finds the compiler without depending on what `devenv` passed down:

```c file:build.c
int main(void)
{
    if (!load_env()) {
        printf("build: no compiler\n");
        return 1;
    }
    // ... existing err, exit_code, and the two run_process calls ...
```

**Checkpoint.** `devenv.c` changed, so stop `devenv`, run the bootstrap script, and start `.\devenv.exe`. A red and a green look exactly as they did in Lesson 00. The gain is in failures: rename `build.c` for a moment and save any source, and the compiler's own error appears; a program that can't start at all now prints `devenv: run_process: ...` with the reason.

`devenv` and the host stay separate programs: loading a DLL is the host's job. Lesson 17 writes `host.c` on top of the page functions you just tested, and it never calls `run_process`.

> [!note] What was run for this step
> This `devenv.c` was assembled from these edits, compiled with MSVC (`/W4`, no warnings), and run on Windows on top of a scratch platform layer: the first build passed. `posix.c`'s half wasn't run.

When a later lesson shows an older file signature, use this lesson's contract, not a second compatibility API:

| Older snippet | Use instead |
| --- | --- |
| `file_time(S("out/x.dll"), &stamp, &err)` | `file_time(PATH_VIEW("out/x.dll"), &stamp, &err)`; likewise for other path-taking file calls. |
| `String path` assembled at runtime | Prefer `path_join`. To borrow an already assembled `String text`, use `(PathView){ .data = text.data, .length = text.length }`. |
| `read_file(&file, data, cap, &n, &err)` | Pass `BYTE_BUFFER(array)` or a `ByteBuffer` constructed at allocation. Receive a `ByteView bytes`; use `bytes.length` for the count. To hand known text to the parser, borrow `(String){ .data = (const char *)bytes.data, .length = bytes.length }`. |
| `write_file(&file, data, n, &err)` | Pass a `ByteView` from a producer, `BYTE_VIEW("text")`, or explicitly borrow text as `(ByteView){ .data = (const unsigned char *)text.data, .length = text.length }`. |

Use the same rule in your own APIs: grouped storage or a typed span, never parallel pointer and size parameters for the same memory range.

## Predict, then check

1. On your machine, how many bytes does `commit_pages(&pages, page_size() + 1, &err)` commit, and how many physical pages does the process use right after it, before any write? Add a temporary test that checks the first number. (The second is "zero": committing promised the pages, nothing touched them.)
2. Change `EXIT_3` to `cmd /c exit 300` on Windows and `exit 300` on POSIX, and the expectation to 300. Predict each platform's result before you run it. (Windows passes: an exit code is a 32-bit `DWORD`. POSIX fails with `300 vs 44`: `WEXITSTATUS` keeps only the low 8 bits, and 300 − 256 = 44.) That's why the builder treats "nonzero" as failure and never a specific code. Put both lines back.

## What you proved

- The engine has one OS boundary. Tests and engine code include only `platform.h`; `msvc.c` and `posix.c` are the only files that include OS headers, and the same 32 platform tests check both.
- A 32 GB reservation succeeds on your machine; committing grows a prefix of it in whole pages, keeps existing bytes, never shrinks, and refuses to pass the reservation.
- Files round-trip through `PathView`, `ByteBuffer`, and `ByteView`, a slice that isn't NUL-terminated opens the right file, and a rewritten file gets a new timestamp once you allow for the file system's clock.
- `build` runs the compiler and the tests through `run_process` and fails with status 1 when either one fails.

What you haven't proved: which pages are physically resident (no test may touch uncommitted memory to find out), that commit failures near the machine's limit are reported well, or anything about `posix.c` on the OS you didn't build on. That's checked the first time you start `devenv` there. **Next:** [02 · Arena](02-arena-tutorial.md) hands out aligned slices of a block, the kind `commit_pages` gives you. Optional, any time after §4.7: [01a · Enum kinds](01a-enum-validation-tutorial.md) makes a zeroed or closed `PlatformFile` an error and turns enum mistakes into build errors.

## Sources and further reading

- Microsoft, [`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc): read the `MEM_COMMIT` and `MEM_RESERVE` rows and the Remarks. Then [Reserving and Committing Memory](https://learn.microsoft.com/en-us/windows/win32/memory/reserving-and-committing-memory) for the same grow-on-demand pattern with a guard page.
- The Open Group, [`mmap`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/mmap.html) and [`mprotect`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/mprotect.html): compare `PROT_NONE` with `PAGE_NOACCESS`.
- Microsoft, [File Times](https://learn.microsoft.com/en-us/windows/win32/sysinfo/file-times): resolution per file system, and when a write time is guaranteed to be visible.
- Microsoft, [`CreateProcessA`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessa): the `lpCommandLine` rules and how the module name is searched.
- Tsoding, [nob.h](https://github.com/tsoding/nob.h): look at `nob_cmd_run` for another `CreateProcess` / `fork` pair written for a C build tool.
