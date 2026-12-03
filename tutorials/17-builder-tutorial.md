# 17 · Builder: build everything, or only the engine DLL

> [!info] What you'll accomplish
> 🏗️ **Build everything, every time**: one run of the builder compiles the test program, the engine DLL, and the host.
>
> 🚚 **Add** `rename_file` to the platform layer, because Windows lets you rename a running `.exe` but not overwrite it, and the host may be running.
>
> 🧬 **Build the engine DLL**: generate C from `engine/engine.mem` in-process, compile it into a fresh `out/engine/engine_<N>.dll`, and only then point `out/engine/current.txt` at it.
>
> 🖥️ **Build the host**: compile `host.c`, the runtime program, which opens the current engine, ticks it three times, and prints its frame counter. It contains no build code.
>
> 🎚️ **Add** the builder's only flag, `build_dll`: build just the hot-reloaded engine DLL. You never type it; Lesson 18 makes `devenv` pass it.
>
> 🔴 **Test-drive** every decision on its own: `arena_printf`, `next_build_number`, `engine_build_command`, and `read_engine_path`.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [04](04-test-watch-tutorial.md) (the builder, the platform layer, arenas, the shared test arena, `build_command`, `watch_snapshot`, and `devenv`), [13](13-c-codegen-tutorial.md) through §6 (`generate_memory_file`, `read_schema`, `Text`, `write_text_file`), and [14](14-dll-migration-tutorial.md) through §5.3 (`engine_instance_open`, `ENGINE_EXPORT`, the `ENGINE_LIVE_LAYOUT` hook, and the `GENERATED`, `SLASH`, and `WITH_SNAPSHOT` macros in `builder.c`). Keep `devenv` running in the repository root: every build in this lesson is a save.

## Where this fits

The builder already does two jobs for `devenv`: it compiles the tests (Lesson 00), and it generates and compiles the fixture DLLs (Lesson 14). It can't be out of date, because `devenv` compiles `build.c` before every build.

Lesson 18's reload loop needs more than tests, and it needs them from three programs with separate jobs. When you save an engine source, `devenv` runs the builder. The builder generates the engine's code from its `.mem` schema, compiles a new engine DLL, and publishes where it put it. A running host notices the published path and reloads. The host never runs the builder. This lesson builds the builder's part and the first, non-reloading host, in three parts:

1. **Groundwork (§1–§4).** `rename_file`, the rule for what one run builds, and a helper that runs one command.
2. **The engine DLL (§5–§6).** `engine/engine.mem` and `engine/engine.c`: a tiny game state, generated declarations, and the exports Lesson 14's host already knows how to call. The builder generates, compiles to a name nothing else uses yet, then publishes that name in `current.txt`. This is also the one part you can build alone, with `build_dll`.
3. **The host (§7).** `host.c` is a small runtime program that opens whatever `current.txt` names. Lesson 18 adds reloading to it.

Here is every file this lesson touches:

| File | What changes | Compiled into |
| --- | --- | --- |
| `platform.h`, `msvc.c`, `posix.c` | `rename_file` (new) | the test program, `build.exe`, `devenv.exe`, `host.exe` |
| `memorymigration/memory/builder.h`, `builder.c` | `arena_printf`, `next_build_number`, `engine_build_command`; `host_compile_command`; output path macros | the test program, `build.exe`, `devenv.exe` |
| `memorymigration/memory/engine_host.h`, `engine_host.c` | `read_engine_path` (new) | the test program, `host.exe` |
| `memorymigration/memory_test/platform_test.c`, `builder_test.c`, `dll_test.c` | the tests | the test program |
| `build.c` | `run_step`, `build_engine`, `build_host`, and the `build_dll` flag | `build.exe` |
| `engine/engine.mem`, `engine/engine.c` (new directory) | the engine's schema and code | `out/engine/engine_<N>.dll` (POSIX `.so`) |
| `host.c` (written here), `devenvlib.c` (deleted) | the host | `out/host.exe` (POSIX `out/host`) |
| `devenv.c` | watches `engine/` too (§5) | `devenv.exe` (POSIX `devenv`), by the bootstrap script |

## 1. `rename_file`: move a file, even a running program

The builder builds everything on every save, and that includes `host.exe`, which may be running. The operating systems disagree about what that allows:

- **Windows** refuses to open a running executable for writing, so the linker can't overwrite `host.exe` (LNK1168, or [LNK1104](https://learn.microsoft.com/en-us/cpp/error-messages/tool-errors/linker-tools-error-lnk1104), the error Lesson 04 met with the test program). It *does* let you rename it: the running image keeps working from its new name. [`MoveFileExA`](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexa) does the rename, and replaces an existing destination only when you pass `MOVEFILE_REPLACE_EXISTING`.
- **POSIX** could overwrite the file, but writing into an executable while it runs is how you crash it. [`rename`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/rename.html) moves the name to a new file and always replaces an existing destination in one step. The running program keeps its open file.

So both platforms use the same flow, built on one new platform function. Declare it after `delete_file`:

```c file:platform.h
// ... existing delete_file declaration ...
/* Replaces to if it exists. Works on a running executable, which Windows won't let you overwrite. */
bool rename_file(String from, String to, Error *err);
```

Add a stub after `delete_file` in **both** `msvc.c` and `posix.c`:

```c file:msvc.c
// ... existing delete_file ...

bool rename_file(String from, String to, Error *err)
{
    (void)from;
    (void)to;
    SET_ERROR(err, "rename_file: not implemented");
    return false;
}
```

### 1.1 Rename a file

The tests read the moved file back, so add two small fixture helpers to `platform_test.c`, after `Files.DeleteFileRemovesIt`. They return `bool` because utest's assertions only work inside a `UTEST` body:

```c file:memorymigration/memory_test/platform_test.c
// ... existing Files.DeleteFileRemovesIt ...

/* Test fixture: creates path holding text. */
static bool write_test_file(String path, const char *text, Error *err)
{
    PlatformFile file = {0};
    return create_directory(S(TEST_DIR), err)
        && create_file(path, &file, err)
        && write_file(&file, text, strlen(text), err)
        && close_file(&file, err);
}

/* Test fixture: reads up to capacity - 1 bytes of path and terminates them. */
static bool read_test_file(String path, char *buffer, size_t capacity, Error *err)
{
    PlatformFile file = {0};
    size_t bytes_read = 0;
    if (!open_file(path, &file, err)) {
        return false;
    }
    bool ok = read_file(&file, buffer, capacity - 1, &bytes_read, err);
    buffer[bytes_read] = '\0';
    return close_file(&file, err) && ok;
}

UTEST(Files, RenameFileMovesIt)
{
    Error err = {0};
    String from = S(TEST_DIR "/rename_from.txt");
    String to = S(TEST_DIR "/rename_to.txt");
    /* An earlier run left to behind; this test is about a destination that doesn't exist. */
    Error ignored = {0};
    delete_file(to, &ignored);
    ASSERT_TRUE_MSG(write_test_file(from, "hp 37", &err), err.message);

    ASSERT_TRUE_MSG(rename_file(from, to, &err), err.message);

    char text[16] = {0};
    EXPECT_TRUE_MSG(read_test_file(to, text, sizeof(text), &err), err.message);
    EXPECT_STREQ("hp 37", text);
    PlatformFile file = {0};
    EXPECT_FALSE(open_file(from, &file, &err));
}
```

Deleting `to` first matters: without it, the second run of the suite would find `rename_to.txt` from the first and test something else.

> [!failure] Red
> Save:
>
> ```text
> [ RUN      ] Files.RenameFileMovesIt
> memorymigration/memory_test/platform_test.c:355: Failure
>   Expected : true
>     Actual : false
>    Message : rename_file: not implemented
> [  FAILED  ] Files.RenameFileMovesIt
> ```

Make the call. Leave the replace flag out for now; the next test asks for it.

```c file:msvc.c
bool rename_file(String from, String to, Error *err)
{
    char native_from[MAX_PATH];
    char native_to[MAX_PATH];
    if (!platform_path(from, native_from, sizeof(native_from), err) ||
        !platform_path(to, native_to, sizeof(native_to), err)) {
        return false;
    }

    if (!MoveFileExA(native_from, native_to, 0)) {
        SET_ERROR(err, "rename_file: MoveFileExA(\"%.*s\", \"%.*s\") failed, err=%lu",
                  (int)from.length, from.data, (int)to.length, to.data, GetLastError());
        return false;
    }
    return true;
}
```

```c file:posix.c
bool rename_file(String from, String to, Error *err)
{
    char native_from[PATH_MAX];
    char native_to[PATH_MAX];
    if (!platform_path(from, native_from, sizeof(native_from), err) ||
        !platform_path(to, native_to, sizeof(native_to), err)) {
        return false;
    }

    /* rename replaces an existing to in one step. */
    if (rename(native_from, native_to) != 0) {
        SET_ERROR(err, "rename_file: rename(\"%.*s\", \"%.*s\") failed: %s",
                  (int)from.length, from.data, (int)to.length, to.data, strerror(errno));
        return false;
    }
    return true;
}
```

Two buffers, because both paths go to the OS and each needs its own NUL ([Lesson 01 §3.1](01-platform-layer-tutorial.md#3.1%20Terminate%20a%20path%20without%20truncating%20it)). `rename` is in `<stdio.h>`, which `posix.c` already includes.

> [!success] Green
> Save: `Files.RenameFileMovesIt` passes on both platforms.

### 1.2 Replace an existing destination

The builder will rename the host to `out/host.old.exe` every time it builds (§7.3), so from the second build on, that file already exists:

```c file:memorymigration/memory_test/platform_test.c
// ... existing Files.RenameFileMovesIt ...

UTEST(Files, RenameFileReplacesTheDestination)
{
    Error err = {0};
    String from = S(TEST_DIR "/replace_from.txt");
    String to = S(TEST_DIR "/replace_to.txt");
    ASSERT_TRUE_MSG(write_test_file(to, "V1", &err), err.message);
    ASSERT_TRUE_MSG(write_test_file(from, "V2", &err), err.message);

    ASSERT_TRUE_MSG(rename_file(from, to, &err), err.message);

    char text[16] = {0};
    EXPECT_TRUE_MSG(read_test_file(to, text, sizeof(text), &err), err.message);
    EXPECT_STREQ("V2", text);
}
```

> [!failure] Red (Windows)
> ```text
> memorymigration\memory_test\platform_test.c:375: Failure
>   Expected : true
>     Actual : false
>    Message : rename_file: MoveFileExA("out/platform_test/replace_from.txt", "out/platform_test/replace_to.txt") failed, err=183
> ```
>
> 183 is `ERROR_ALREADY_EXISTS` ([system error codes](https://learn.microsoft.com/en-us/windows/win32/debug/system-error-codes--0-499-)).

Pass the flag, with a comment that says why it's there:

```c file:msvc.c
    /* Without MOVEFILE_REPLACE_EXISTING, an existing to fails with ERROR_ALREADY_EXISTS. */
    if (!MoveFileExA(native_from, native_to, MOVEFILE_REPLACE_EXISTING)) {
```

> [!success] Green
> Save: both `Rename` tests pass.

On POSIX the test passes on its first run, because `rename` replaces by definition. Check that it can fail: temporarily replace the `rename(...)` call in `posix.c` with `link(native_from, native_to) != 0 || unlink(native_from) != 0`, which moves a file but refuses an existing destination. The test goes red with `failed: File exists`. Restore `rename`.

### 1.3 Name the file that's missing

```c file:memorymigration/memory_test/platform_test.c
// ... existing Files.RenameFileReplacesTheDestination ...

UTEST(Files, RenameFileNamesAMissingSource)
{
    Error err = {0};

    EXPECT_FALSE(rename_file(S(TEST_DIR "/never_created.txt"), S(TEST_DIR "/anywhere.txt"), &err));
    EXPECT_TRUE(strstr(err.message, "never_created.txt") != NULL);
}
```

It passes at once: the error branch you wrote in §1.1 already names both paths. To see that it can fail, temporarily delete the `SET_ERROR` line in your platform file: the message stays empty and the `strstr` check goes red. Restore it.

**Checkpoint.** Save: every test passes.

## 2. One flag, and no staleness checks

| Command | What it builds | Who runs it |
| --- | --- | --- |
| `build.exe` | everything: the fixtures and the test program, the engine DLL, the host | `devenv`, on every save outside `engine/` from Lesson 18 on |
| `build.exe build_dll` | only the hot-reloaded engine DLL | `devenv`, on a save inside `engine/` (Lesson 18) |

There is no third command, and you type neither of these: `devenv` does.

**Everything, always.** The builder doesn't compare timestamps to skip work. A build that skips has to know every input of every output, and a missing entry shows up as an old file that looks new. This code base is small enough to compile in full, so the builder doesn't take that risk.

**Why `build_dll` exists.** The reload loop has to feel immediate, and an engine edit changes one DLL. Compiling the fixtures, the tests, and the host first would only delay the reload.

**The builder is never stale either.** `nob.h` makes the build program notice that its own source changed and rebuild itself. Here `devenv` compiles `build.c` before every full build, so there is nothing to notice.

## 3. One helper for "run this, say what failed"

`build.c` is about to run two more commands (the engine and the host). Add one helper above `main`, after `compile_tests`:

```c file:build.c
// ... existing compile_tests ...

/* Runs one command; on failure prints what failed and returns 1. */
int run_step(String command, const char *what)
{
    Error err = {0};
    int exit_code = 0;
    if (!run_process(command, &exit_code, &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    if (exit_code != 0) {
        printf("build: %s failed (exit code %d)\n", what, exit_code);
        return 1;
    }
    return 0;
}
```

`compile_tests` and `build_fixtures` keep their own code.

## 4. `main` collects results

Each part of the build should run even when another part is red: a typo in a test shouldn't stop the engine from being published. So `main` collects the results instead of returning at the first failure. Replace its last line:

```c file:build.c
    // ... existing build_command for the tests ...

    /* Every part runs; one red part makes the whole build red. */
    int failed = compile_tests(&arena, compile_command);
    return failed;
}
```

Write each later part as its own statement, `failed |= build_engine(&arena);`. C doesn't say which operand of `a() | b()` runs first, and here the order matters.

**Checkpoint.** Save: every test passes, exactly as before.

## 5. The engine

Until now every DLL was a test fixture under `memorymigration/memory_test/`. The engine gets its own top-level directory, `engine/`, because it's the product, not a test: the host loads it and Lesson 18 reloads it while you edit it.

Create the schema. It's Lesson 13's language: one struct, scalar fields.

```text file:engine/engine.mem
struct Game {
    u32 frame
    i32 hp
}
```

The engine build (§6) runs `generate_memory_file` on it and writes three files to `out/generated/engine/`. The one you'll use by name is `memory.h`:

```c
typedef struct {
    uint32_t frame;
    int32_t hp;
} Game;

typedef struct {
    Game region_Game;
} EngineMemory;
```

Create the engine:

```c file:engine/engine.c
/* Before the include: this engine describes its own live block (Lesson 14 §5.3). */
#define ENGINE_LIVE_LAYOUT
#include "memory_layout.inc"

/* The whole state is the generated aggregate: one Game region at offset 0. */
ENGINE_EXPORT uint64_t ENGINE_CALL engine_state_size(void)
{
    return sizeof(EngineMemory);
}

ENGINE_EXPORT bool ENGINE_CALL engine_init(void *block, uint64_t size, Error *err)
{
    if (err == NULL) {
        return false;
    }
    if (block == NULL || size < sizeof(EngineMemory)) {
        return layout_error(err, "engine: state block too small");
    }
    EngineMemory *memory = block;
    *memory = (EngineMemory){0};
    memory->region_Game.hp = 100;
    return true;
}

/* This engine never moves Game, so the live layout is the generated one. */
static bool describe_live(const void *block, uint64_t size, RegionLayout *region,
                          EngineLayout *layout, Error *err)
{
    (void)layout;
    if (block == NULL || size < sizeof(EngineMemory)) {
        return layout_error(err, "engine: invalid live state block");
    }
    *region = regions[0];
    return true;
}

/* One tick. Returns the new frame count, so the host can print it without knowing Game. */
ENGINE_EXPORT uint32_t ENGINE_CALL engine_update(void *state)
{
    EngineMemory *memory = state;
    memory->region_Game.frame += 1;
    return memory->region_Game.frame;
}
```

It's Lesson 14's `engine_fixture.c` with the test scaffolding removed. What each part does:

- **`memory_layout.inc`** brings in the generated `memory.h` (so `Game` and `EngineMemory` exist), the field and region tables, and the three exports every generated layout has: `engine_api_version`, `engine_get_layout_size`, and `engine_get_layout` (Lesson 13 §5, Lesson 14 §4.1). `-I out/generated/engine` on the compile line makes the include find this build's copy.
- **`engine_state_size` and `engine_init`** are what Lesson 14's `engine_instance_open` calls: the host commits `engine_state_size()` bytes of its reservation, then lets the engine fill them. Defaults live here, in the engine: `frame` starts at 0, `hp` at 100.
- **`describe_live`** is the hook `engine_get_layout` calls when the host passes a live block, which `engine_instance_open` always does. Without `ENGINE_LIVE_LAYOUT`, the open fails with `this fixture only describes a fixed layout` (Lesson 14 §5.3). Lesson 14's fixture took `Player`'s offset from its own index; this engine *is* the generated aggregate, so the generated row is already right.
- **`engine_update`** is the demo function: it changes state the host owns and returns a number the host can print. The host never casts the block to `EngineMemory`; that struct belongs to this build, and the next build may lay it out differently.

`layout_error` comes from `layout_snapshot.h`, which the generated suffix includes; `layout_snapshot.c` and `arena.c` are compiled into the DLL, as for Lesson 14's fixtures.

### 5.1 Watch the new directory

`devenv` doesn't know `engine/` yet. Add it to `directories` in `devenv.c`, keeping any you added in Lesson 14:

```c file:devenv.c
static const char *const directories[] = { ".", "memory", "memory_test", "memory_test/schemas", "memory/templates", "engine" };
```

Stop `devenv`, run the bootstrap script, and start `.\devenv.exe` again. For now a save in `engine/` builds everything. Lesson 18 moves the directory to its own set, which runs `build_dll`.

## 6. The engine build

The engine build does three things, in this order, and stops at the first failure:

1. **Generate** `engine/engine.mem` into `out/generated/engine/` by calling Lesson 13's `generate_memory_file` directly. `build.exe` already links the generator (Lesson 14 §3.6), so there's no generator program to run.
2. **Compile** `engine/engine.c` to a name no earlier build used: `out/engine/engine_<N>.dll` (POSIX `.so`), with its own `engine_<N>.pdb` on Windows.
3. **Publish**: only if the compile succeeded, write that path to `out/engine/current.txt`.

**Why a new name for every build.** Lesson 18 loads V2 *beside* V1: V1 stays loaded and running while V2 loads, so the migration can copy from V1's state and roll back to it if anything fails. Three things break if both builds share one path:

- Windows keeps a loaded DLL's file open, so the linker can't overwrite `engine.dll` while the host runs it: LNK1104 again.
- [`LoadLibraryA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibrarya) given the path of a module that's already loaded returns the **same handle**, V1's, instead of loading the new file. POSIX `dlopen` does the same for a path it already has open ([`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html): "only a single copy of an executable object file shall be brought into the address space").
- A debugger attached to the host holds the loaded DLL's PDB open, so the linker can't rewrite `engine.pdb` either. Naming the PDB after the DLL ([`/PDB`](https://learn.microsoft.com/en-us/cpp/build/reference/pdb-use-program-database)) gives each build its own.

**Why `current.txt`.** The host needs to know which `engine_<N>` is newest, and "newest file in a directory" means listing directories, which the platform layer can't do. One small file that the builder writes and the host reads is simpler. And writing it *last*, only after the compile succeeded, means a failed build leaves it naming the last good engine.

**Where N comes from.** It's one more than the number in `current.txt`, so building twice gives `engine_0` and `engine_1`. A build that fails doesn't publish, so the next attempt reuses its number.

Three pure pieces need tests: formatting text into the arena, reading N back out of `current.txt`, and assembling the compile command.

### 6.1 `arena_printf`: formatted text, exactly as long as it needs

The DLL path and the command both depend on N, so they can't be string literals like Lesson 14's fixture commands. `arena_printf` formats into the arena: it asks [`vsnprintf`](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.19.6.12) for the length first by passing no buffer, then allocates exactly that plus the NUL, then formats. Lesson 13's `Text` does a similar job with a capacity you choose up front; this one sizes itself, and keeps `builder.c` free of the generator. That matters because `devenv.c` includes `builder.c` for its watch functions and has no use for a generator.

Declare it at the end of `builder.h`:

```c file:memorymigration/memory/builder.h
// ... existing should_rebuild declaration ...
/* printf into exactly the bytes the text needs, plus a terminator, from arena. */
bool arena_printf(Arena *arena, String *out, const char *format, ...);
```

Add `#include <stdarg.h>` at the top of `builder.c`, and a stub at its end that casts away `arena` and `format` and returns `false`. Then:

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch tests ...

UTEST(ArenaPrintf, FormatsANumber)
{
    Arena *arena = test_arena_reset();
    String text = {0};

    ASSERT_TRUE(arena_printf(arena, &text, "engine_%u", 7u));
    EXPECT_STREQ("engine_7", text.data);
    EXPECT_EQ(strlen("engine_7"), text.length);
}
```

> [!failure] Red
> `Expected : true` / `Actual : false` at the `ASSERT_TRUE`.

Fake it: `*out = S("engine_7"); return true;` (keep the casts).

> [!success] Green
> Save: passes.

The fake ignores the format, and it doesn't use the arena. One test catches both:

```c file:memorymigration/memory_test/builder_test.c
// ... existing ArenaPrintf.FormatsANumber ...

UTEST(ArenaPrintf, TakesOnlyTheBytesItWrites)
{
    Arena *arena = test_arena_reset();
    String text = {0};

    ASSERT_TRUE(arena_printf(arena, &text, "%s_%u", "engine", 12u));
    EXPECT_STREQ("engine_12", text.data);
    /* 9 characters plus the NUL, all from the arena. */
    EXPECT_EQ(10u, arena->used);
}
```

> [!failure] Red
> ```text
>   Expected : "engine_12"
>     Actual : "engine_7"
> builder_test.c:218: Failure
>   Expected : (10u) == (arena->used)
>     Actual : 10 vs 0
> ```

```c file:memorymigration/memory/builder.c
bool arena_printf(Arena *arena, String *out, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    /* With no buffer, vsnprintf returns the length it would write. */
    int length = vsnprintf(NULL, 0, format, args);
    va_end(args);

    char *text = arena_alloc(arena, (size_t)length + 1, 1);
    if (text == NULL) {
        return false;
    }
    va_start(args, format);
    vsnprintf(text, (size_t)length + 1, format, args);
    va_end(args);

    *out = (String){ .data = text, .length = (size_t)length };
    return true;
}
```

A `va_list` can be walked only once, so the second pass starts it again with `va_start`. MSVC's `vsnprintf` has returned the C99 length for a `NULL` buffer since Visual Studio 2015 ([`vsnprintf`](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/vsnprintf-vsnprintf-vsnprintf-l-vsnwprintf-vsnwprintf-l)).

> [!success] Green
> Save: both `ArenaPrintf` tests pass.

Last, Lesson 04 §2.3's rule: a too-small arena fails without moving the cursor.

```c file:memorymigration/memory_test/builder_test.c
// ... existing ArenaPrintf.TakesOnlyTheBytesItWrites ...

UTEST(ArenaPrintf, ArenaTooSmallLeavesCursorAlone)
{
    Arena *arena = test_arena_reset();
    /* Real storage is 32 bytes; advertise 9, one short of "engine_12" and its NUL. */
    unsigned char *backing = arena_alloc(arena, 32, 1);
    ASSERT_TRUE(backing != NULL);
    Arena small;
    arena_init(&small, backing, 9);
    String text = {0};

    EXPECT_FALSE(arena_printf(&small, &text, "%s_%u", "engine", 12u));
    EXPECT_EQ(0u, small.used);
}
```

It passes at once, because `arena_alloc` refuses without moving. Check it can fail: change `(size_t)length + 1` to `(size_t)length` in the `arena_alloc` call. Nine bytes now "fit", so the test goes red with `Actual : true` and `0 vs 9` (and the previous test with `10 vs 9`). `vsnprintf` still writes its NUL into byte 9 of the 32 real bytes, so the red is safe. Restore the `+ 1`.

### 6.2 `next_build_number`: read N back from `current.txt`

`current.txt` holds exactly what the engine build wrote: `out/engine/engine_7.so` on POSIX, `out\engine\engine_7.dll` on Windows. The function gets its text as a `String` and produces the next number. Two choices to make first:

- **No file yet.** A fresh checkout has no `current.txt`. The caller passes an empty `String`, and the answer is 0: `engine_0`.
- **Anything else that isn't an engine path.** Refuse, and let the builder say so. The tempting alternative, starting over at 0, could pick a name a running host still has loaded: Windows would then fail at link time with a less helpful error, and on POSIX you'd overwrite a loaded library. A hand-edited or truncated `current.txt` is rare; a clear "delete it" message beats a guess.

Add the output names to `builder.h`, next to `BUILDER_EXE` in each branch, and the shared one after the `#endif`:

```c file:memorymigration/memory/builder.h
#ifdef _WIN32
// ... existing TEST_EXE, BUILDER_EXE ...
#define HOST_EXE "out\\host.exe"
#define HOST_OLD "out\\host.old.exe"
#define ENGINE_DIR "out\\engine\\"
#define DLL_EXTENSION ".dll"
#else
// ... existing TEST_EXE, BUILDER_EXE ...
#define HOST_EXE "out/host"
#define HOST_OLD "out/host.old"
#define ENGINE_DIR "out/engine/"
#define DLL_EXTENSION ".so"
#endif
/* The builder writes the newest engine's path here, and only after it compiled. */
#define ENGINE_CURRENT ENGINE_DIR "current.txt"
```

Declare the function at the end of `builder.h`, and add `#include <stdint.h>` to its includes for `uint32_t`:

```c file:memorymigration/memory/builder.h
// ... existing arena_printf declaration ...
/* current is the text of current.txt; empty means there was no earlier build. */
bool next_build_number(String current, uint32_t *next);
```

Stub it to return `false`. The tests spell each expected path with one macro, so the same tests run on both platforms. Put it above the first `EngineBuild` test:

```c file:memorymigration/memory_test/builder_test.c
// ... existing ArenaPrintf tests ...

/* The exact text the builder writes to current.txt for build n. */
#define ENGINE_DLL(n) ENGINE_DIR "engine_" #n DLL_EXTENSION

UTEST(EngineBuild, NoEarlierBuildStartsAtZero)
{
    uint32_t next = 99;

    ASSERT_TRUE(next_build_number(S(""), &next));
    EXPECT_EQ(0u, next);
}
```

`#n` turns the macro argument into a string literal, so `ENGINE_DLL(7)` is `"out/engine/" "engine_" "7" ".so"`, one literal after concatenation. `next` starts at 99 so that "never written" can't pass for 0.

> [!failure] Red
> `Expected : true` / `Actual : false`.

Fake it: `*next = 0; return true;`.

> [!success] Green
> Passes.

```c file:memorymigration/memory_test/builder_test.c
// ... existing EngineBuild.NoEarlierBuildStartsAtZero ...

UTEST(EngineBuild, NextAfterSevenIsEight)
{
    uint32_t next = 99;

    ASSERT_TRUE(next_build_number(S(ENGINE_DLL(7)), &next));
    EXPECT_EQ(8u, next);
}
```

> [!failure] Red
> `Expected : (8u) == (next)` / `Actual : 8 vs 0`.

Read one digit where the number starts, right after `out/engine/engine_`:

```c file:memorymigration/memory/builder.c
bool next_build_number(String current, uint32_t *next)
{
    if (current.length == 0) {
        *next = 0;
        return true;
    }
    const String prefix = S(ENGINE_DIR "engine_");
    /* Fake: one digit, right after the prefix. */
    *next = (uint32_t)(current.data[prefix.length] - '0') + 1;
    return true;
}
```

`S()` works on `ENGINE_DIR "engine_"` because the two literals join into one. The fake reads index `prefix.length` unchecked; every input so far is long enough, and the next tests replace it before a short one arrives.

> [!success] Green
> Passes.

```c file:memorymigration/memory_test/builder_test.c
// ... existing EngineBuild.NextAfterSevenIsEight ...

UTEST(EngineBuild, ReadsEveryDigit)
{
    uint32_t next = 99;

    ASSERT_TRUE(next_build_number(S(ENGINE_DLL(12)), &next));
    EXPECT_EQ(13u, next);
}
```

> [!failure] Red
> `Actual : 13 vs 2`: one digit, `1`, plus one.

Read digits until one isn't. The loop stops at `current.length`, so it never reads past the text:

```c file:memorymigration/memory/builder.c
    const String prefix = S(ENGINE_DIR "engine_");
    uint32_t number = 0;
    for (size_t i = prefix.length; i < current.length; i += 1) {
        const char digit = current.data[i];
        if (digit < '0' || digit > '9') {
            break;
        }
        number = number * 10 + (uint32_t)(digit - '0');
    }
    *next = number + 1;
    return true;
```

`number * 10 + digit` is the usual decimal accumulation: for `12`, `0 * 10 + 1 = 1`, then `1 * 10 + 2 = 12`. `digit - '0'` works because C guarantees the digit characters are consecutive ([C99 §5.2.1](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) ¶3).

> [!success] Green
> All three pass.

Now the refusals. This one is about the start of the text:

```c file:memorymigration/memory_test/builder_test.c
// ... existing EngineBuild.ReadsEveryDigit ...

UTEST(EngineBuild, RejectsAnotherPath)
{
    uint32_t next = 99;

    EXPECT_FALSE(next_build_number(S(ENGINE_DIR "motor_7" DLL_EXTENSION), &next));
    EXPECT_FALSE(next_build_number(S("7"), &next));
}
```

> [!failure] Red
> Both expectations fail with `Actual : true`: neither text has digits where the loop looks (the second is shorter than the prefix, so the loop doesn't run at all), so both come out as "build 0, next is 1".

Compare the prefix. `memcmp` reads `prefix.length` bytes, so the length check has to come first: on `"7"` it would otherwise read 17 bytes past the end. That's why the guard arrives together with the comparison it protects, and why `"7"` is in this test.

```c file:memorymigration/memory/builder.c
    const String prefix = S(ENGINE_DIR "engine_");
    /* Measure before comparing, so memcmp never reads past the end of current. */
    if (current.length < prefix.length) {
        return false;
    }
    if (memcmp(current.data, prefix.data, prefix.length) != 0) {
        return false;
    }
    uint32_t number = 0;
    // ... the digit loop and the rest, unchanged ...
```

> [!success] Green
> Passes.

Then the end:

```c file:memorymigration/memory_test/builder_test.c
// ... existing EngineBuild.RejectsAnotherPath ...

UTEST(EngineBuild, RejectsAnotherExtension)
{
    uint32_t next = 99;

    EXPECT_FALSE(next_build_number(S(ENGINE_DIR "engine_7.pdb"), &next));
}
```

> [!failure] Red
> `Actual : true`. The loop stops at the `.` and returns 8; nothing looks at what follows.

Compare the suffix too, and stop the digit loop where it starts. The length check grows to cover both comparisons:

```c file:memorymigration/memory/builder.c
    const String prefix = S(ENGINE_DIR "engine_");
    const String suffix = S(DLL_EXTENSION);
    /* Measure before comparing, so neither memcmp reads past the end of current. */
    if (current.length < prefix.length + suffix.length) {
        return false;
    }
    if (memcmp(current.data, prefix.data, prefix.length) != 0) {
        return false;
    }
    const size_t digits_end = current.length - suffix.length;
    if (memcmp(current.data + digits_end, suffix.data, suffix.length) != 0) {
        return false;
    }
    uint32_t number = 0;
    for (size_t i = prefix.length; i < digits_end; i += 1) {
        // ... the digit check and accumulation, unchanged ...
    }
```

`current.length - suffix.length` can't wrap, because the check above it proved `current.length` is at least `prefix.length + suffix.length`. For `out/engine/engine_7.so` (22 bytes): prefix 18, suffix 3, so the digits are bytes 18 up to 19.

> [!success] Green
> Passes.

Last, what's between them:

```c file:memorymigration/memory_test/builder_test.c
// ... existing EngineBuild.RejectsAnotherExtension ...

UTEST(EngineBuild, RejectsAMissingOrBrokenNumber)
{
    uint32_t next = 99;

    EXPECT_FALSE(next_build_number(S(ENGINE_DIR "engine_" DLL_EXTENSION), &next));
    EXPECT_FALSE(next_build_number(S(ENGINE_DIR "engine_7x" DLL_EXTENSION), &next));
}
```

> [!failure] Red
> Both fail with `Actual : true`. With no digits the loop never runs and `number` stays 0; with `7x` the loop's `break` drops the `x` and returns 8.

Require at least one digit, and make a non-digit a refusal instead of a `break`. The finished function:

```c file:memorymigration/memory/builder.c
bool next_build_number(String current, uint32_t *next)
{
    if (current.length == 0) {
        *next = 0;
        return true;
    }
    const String prefix = S(ENGINE_DIR "engine_");
    const String suffix = S(DLL_EXTENSION);
    /* Measure before comparing, so neither memcmp reads past the end of current. */
    if (current.length < prefix.length + suffix.length) {
        return false;
    }
    if (memcmp(current.data, prefix.data, prefix.length) != 0) {
        return false;
    }
    const size_t digits_end = current.length - suffix.length;
    if (memcmp(current.data + digits_end, suffix.data, suffix.length) != 0) {
        return false;
    }
    if (digits_end == prefix.length) {
        return false;
    }
    uint32_t number = 0;
    for (size_t i = prefix.length; i < digits_end; i += 1) {
        const char digit = current.data[i];
        if (digit < '0' || digit > '9') {
            return false;
        }
        number = number * 10 + (uint32_t)(digit - '0');
    }
    *next = number + 1;
    return true;
}
```

> [!success] Green
> Save: all six `EngineBuild` tests pass.

One limit is left on purpose: ten or more digits would overflow `uint32_t` and wrap. Only a hand-edited file has them; you'd need four billion builds to get there.

### 6.3 `engine_build_command`: the DLL path and the command that writes it

The compile line follows Lesson 14's `FIXTURE_DLL`, with three differences: the output name has N in it, the PDB does too, and `/Zi` (`-g`) is on, because this is the DLL you'll debug. Add the macros to `builder.c` after `fixture_dll_command_count` (they use `GENERATED`, `SLASH`, and `WITH_SNAPSHOT` from Lesson 14, which are defined above):

```c file:memorymigration/memory/builder.c
// ... existing fixture_dll_commands and fixture_dll_command_count ...

#define ENGINE_GENERATED GENERATED "engine"
#define ENGINE_SOURCES "engine" SLASH "engine.c " WITH_SNAPSHOT

/* C11 like the fixture DLLs: engine.c includes the generated layout. %s is the DLL path. */
#ifdef _WIN32
#define ENGINE_COMPILE                                                         \
    "cl /nologo /std:c11 /W4 /Zi /LD -I memorymigration\\memory -I " ENGINE_GENERATED \
    " /Fo:" ENGINE_DIR " /Fd:" ENGINE_DIR " /Fe:%s " ENGINE_SOURCES               \
    " /link /PDB:" ENGINE_DIR "engine_%u.pdb"
#else
#define ENGINE_COMPILE                                                         \
    "cc -std=c11 -Wall -Wextra -pedantic -g -shared -fPIC -I memorymigration/memory -I " ENGINE_GENERATED \
    " -o %s " ENGINE_SOURCES
#endif
```

`ENGINE_COMPILE` is a `printf` format: `%s` takes the DLL path, and on Windows `%u` takes N again for the PDB. Everything after `/link` goes to the linker. `/Fo:` and `/Fd:` keep the engine's object files and compile-time PDB in `out\engine\`, apart from the test program's in `out\`.

Declare the function at the end of `builder.h`:

```c file:memorymigration/memory/builder.h
// ... existing next_build_number declaration ...
bool engine_build_command(Arena *arena, uint32_t number, String *dll_path, String *command);
```

It returns both strings because they must agree: the command writes the file whose name goes into `current.txt`. Stub it to return `false`, then:

```c file:memorymigration/memory_test/builder_test.c
// ... existing EngineBuild.RejectsAMissingOrBrokenNumber ...

UTEST(EngineBuild, CommandWritesTheDllItNames)
{
    Arena *arena = test_arena_reset();
    String dll_path = {0};
    String command = {0};

    ASSERT_TRUE(engine_build_command(arena, 7, &dll_path, &command));
    EXPECT_STREQ(ENGINE_DLL(7), dll_path.data);
    EXPECT_TRUE(strstr(command.data, dll_path.data) != NULL);
#ifdef _WIN32
    EXPECT_TRUE(strstr(command.data, "/PDB:" ENGINE_DIR "engine_7.pdb") != NULL);
#endif
}
```

The PDB check runs only where there is a PDB. The test doesn't compare the whole command with a literal: that would copy `ENGINE_COMPILE` into the test and prove nothing. It checks the two facts the rest of the builder depends on.

> [!failure] Red
> `Expected : true` / `Actual : false`.

Write it with `7u` in place of `number` in both calls (and `(void)number;`), the hard-coded fake:

```c file:memorymigration/memory/builder.c
bool engine_build_command(Arena *arena, uint32_t number, String *dll_path, String *command)
{
    if (!arena_printf(arena, dll_path, ENGINE_DIR "engine_%u" DLL_EXTENSION, number)) {
        return false;
    }
#ifdef _WIN32
    /* The PDB gets the number too: a debugger keeps the loaded build's PDB open. */
    return arena_printf(arena, command, ENGINE_COMPILE, dll_path->data, number);
#else
    return arena_printf(arena, command, ENGINE_COMPILE, dll_path->data);
#endif
}
```

That's the finished version; for the fake, read `7u` for each `number`. The two branches pass different argument lists because their formats differ; one call with an unused extra argument is legal C, but clang's `-Wformat` would rightly flag it if `arena_printf` were ever marked as printf-like.

> [!success] Green (with the fake)
> Passes.

```c file:memorymigration/memory_test/builder_test.c
// ... existing EngineBuild.CommandWritesTheDllItNames ...

UTEST(EngineBuild, EachBuildGetsItsOwnName)
{
    Arena *arena = test_arena_reset();
    String dll_path = {0};
    String command = {0};

    ASSERT_TRUE(engine_build_command(arena, 8, &dll_path, &command));
    EXPECT_STREQ(ENGINE_DLL(8), dll_path.data);
    EXPECT_TRUE(strstr(command.data, dll_path.data) != NULL);
#ifdef _WIN32
    EXPECT_TRUE(strstr(command.data, "/PDB:" ENGINE_DIR "engine_8.pdb") != NULL);
#endif
}
```

> [!failure] Red
> `Expected : "out/engine/engine_8.so"` / `Actual : "out/engine/engine_7.so"`.

> [!success] Green
> Pass `number` as shown above. Both pass.

Finally, the contract between the two halves of the engine build: what the command names, `next_build_number` must read back.

```c file:memorymigration/memory_test/builder_test.c
// ... existing EngineBuild.EachBuildGetsItsOwnName ...

UTEST(EngineBuild, ReadsBackTheNameItWrites)
{
    Arena *arena = test_arena_reset();
    String dll_path = {0};
    String command = {0};
    uint32_t next = 99;

    ASSERT_TRUE(engine_build_command(arena, 41, &dll_path, &command));
    ASSERT_TRUE(next_build_number(dll_path, &next));
    EXPECT_EQ(42u, next);
}
```

It passes at once. Its job is the future: if you rename the DLLs one day and update `ENGINE_DLL` in the tests along with the format, this test still notices when `next_build_number` was left behind. Check it: change `"engine_%u"` to `"engine-%u"` in `engine_build_command` and it fails along with the two command tests. Restore it.

### 6.4 Wire the engine build

Add `build_engine` to `build.c` after `run_step`. Every decision in it is a tested call; what's left is the order:

```c file:build.c
// ... existing run_step ...

/* Generate, compile to a fresh name, then publish the name. Not unit-tested: glue over tested calls. */
int build_engine(Arena *arena)
{
    Error err = {0};
    /* create_directory isn't recursive; out/ already exists. */
    if (!create_directory(S(GENERATED), &err) || !create_directory(S(ENGINE_DIR), &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    /* Scratch: nothing from generation is needed once the files are written. */
    Arena scratch = *arena;
    if (!generate_memory_file(&scratch, S("engine" SLASH "engine.mem"), S(ENGINE_GENERATED), &err)) {
        printf("build: engine.mem: %s\n", err.message);
        return 1;
    }

    /* No current.txt means no earlier build: start at engine_0. */
    String current = {0};
    PlatformFile probe = {0};
    Error ignored = {0};
    if (open_file(S(ENGINE_CURRENT), &probe, &ignored)) {
        close_file(&probe, &ignored);
        if (!read_schema(S(ENGINE_CURRENT), arena, 256, &current, &err)) {
            printf("build: %s\n", err.message);
            return 1;
        }
    }
    uint32_t number = 0;
    if (!next_build_number(current, &number)) {
        printf("build: %s holds \"%.*s\", not an engine path; delete it to start again at 0\n",
               ENGINE_CURRENT, (int)current.length, current.data);
        return 1;
    }

    String dll_path = {0};
    String command = {0};
    if (!engine_build_command(arena, number, &dll_path, &command)) {
        printf("build: the arena is too small for the engine command\n");
        return 1;
    }
    if (run_step(command, "compiling the engine") != 0) {
        /* current.txt still names the last good engine. */
        return 1;
    }

    /* Only now, after the compile succeeded, does current.txt name the new DLL. */
    Text current_text = {0};
    if (!text_init(&current_text, arena, dll_path.length + 1) ||
        !text_append(&current_text, "%.*s", (int)dll_path.length, dll_path.data) ||
        !write_text_file(S(ENGINE_CURRENT), &current_text, &err)) {
        printf("build: could not write %s: %s\n", ENGINE_CURRENT, err.message);
        return 1;
    }
    printf("build: engine %.*s\n", (int)dll_path.length, dll_path.data);
    return 0;
}
```

Notes on the glue:

- **Generation is in-process.** `generate_memory_file` is the function Lesson 13's acceptance tests call; `generate_memory_file` creates `out/generated/engine/` itself, as long as `out/generated/` exists. `Arena scratch = *arena;` is Lesson 14's trick: generation's working memory is reused by whatever comes next.
- **Reading `current.txt` reuses Lesson 13's `read_schema`**, which reads any small file into the arena; the name is historical. The `open_file` probe distinguishes "no file" (start at 0) from "a file I couldn't read" (stop). 256 bytes is far more than the longest path the builder writes.
- **Writing it reuses `write_text_file`**: `create_file` truncates, `write_file` writes, `close_file` closes. That leaves a tiny window in which `current.txt` exists but is empty or half-written, and a running host can read it in that window: the host polls the file on its own schedule and doesn't know when a build is running. Lesson 18 closes the window on the reading side. The host acts on a path only after two polls in a row read the same text, which is Lesson 04's settle rule applied to one file. If the builder dies in the window, `next_build_number` refuses the truncated text and tells you to delete the file.
- **Why not write a temporary file and rename it over `current.txt`?** That's the usual way to publish a file in one step, and §1 gave you `rename_file`. It was tried while verifying this lesson, on Windows, with one process publishing 20,000 times and another reading as fast as it could. Readers never saw a partial path, but 6,577 of the 20,000 renames failed with `MoveFileExA(...) failed, err=5` (access denied while the reader had the file open), and 238 reads found no file at all. The plain rewrite never failed to publish; instead 6,964 of 29,156 reads came back empty. That test is far harsher than a host polling four times a second, but it shows which way each approach fails. A build that can't publish costs you a rebuild. A reader that sees an empty file only has to look again, and the settle rule already makes it do that.

Then call it from `main`, which also learns its only flag:

```c file:build.c
int main(int argc, char **argv)
{
    bool dll_only = argc == 2 && strcmp(argv[1], "build_dll") == 0;
    if (argc > 1 && !dll_only) {
        printf("usage: build [build_dll]\n");
        return 2;
    }
    // ... existing load_env, pages, arena ...

    if (dll_only) {
        /* Only what the running host hot-reloads. */
        return build_engine(&arena);
    }

    // ... existing build_command for the tests ...

    /* Every part runs; one red part makes the whole build red. */
    int failed = compile_tests(&arena, compile_command);
    failed |= build_engine(&arena);
    return failed;
}
```

**Checkpoint.** Save `build.c`, let it finish, then save `engine/engine.c`. Each save builds everything, so each ends with a new engine:

```text
==== . changed ====
build.c
... the fixtures and the test program ...
engine.c
layout_snapshot.c
arena.c
Generating Code...
   Creating library out\engine\engine_0.lib and object out\engine\engine_0.exp
build: engine out\engine\engine_0.dll
... the test run ...
==== PASS ====

==== engine changed ====
...
build: engine out\engine\engine_1.dll
...
```

Then look at what's on disk:

```text
> type out\engine\current.txt
out\engine\engine_1.dll
> dir /b out\engine
arena.obj
current.txt
engine.obj
engine_0.dll   engine_0.exp   engine_0.ilk   engine_0.lib   engine_0.pdb
engine_1.dll   engine_1.exp   engine_1.ilk   engine_1.lib   engine_1.pdb
layout_snapshot.obj
vc140.pdb
```

(`dir /b` prints one name per line; they're grouped here. Your numbers may be higher: every save is a build.) On POSIX the names end in `.so`, and `cat out/engine/current.txt` prints the path. macOS also leaves an `engine_N.so.dSYM` folder per build. Every build leaves its files behind; delete `out/engine/` whenever no host is running, and the next build starts again at `engine_0`.

> [!failure] Checkpoint: a broken engine doesn't publish
> Delete the `;` after `memory->region_Game.frame += 1` in `engine.c` and save. The compiler's error, then `build: compiling the engine failed (exit code 2)` (clang: `exit code 1`), then `==== FAIL ====`. `current.txt` still names the last good engine. Put the `;` back: the next build gets the number the failed one would have had.

`build_dll` runs the same `build_engine`. Nothing passes it yet; Lesson 18 §11 does.

**Common failures**

- **`build: engine.mem: could not read schema: ...`**: `engine/engine.mem` is missing or you're not in the repository root.
- **`build: engine.mem: invalid .mem schema`**: Lesson 13's parser rejected it. Compare it with the schema above; only `i32` and `u32` are types.
- **`build: out/engine/current.txt holds "...", not an engine path`**: someone edited it, or a build died while writing it. Close the host and delete the file.
- **`cannot open include file: 'memory_layout.inc'`**: the `-I` in `ENGINE_COMPILE` doesn't match where generation wrote. Both use `ENGINE_GENERATED`; check you didn't type the path twice.

## 7. The host build

### 7.1 `read_engine_path`: the host's side of `current.txt`

The host needs the path as a NUL-terminated `char` array, because `engine_instance_open` passes it to `load_library`. Lesson 18's host reads the same file several times a second to notice a new engine, and the tests call that code too. So the reader goes in the host library, `engine_host.c`, not in `host.c`. Declare it at the end of `engine_host.h`:

```c file:memorymigration/memory/engine_host.h
// ... existing engine_instance_close declaration ...
/* Reads the DLL path the builder wrote to current_path, terminated for load_library. */
bool read_engine_path(String current_path, char *dll_path, size_t capacity, Error *err);
```

Stub it with `SET_ERROR(err, "read_engine_path: not implemented"); return false;`. The tests write their own `current.txt` under `out/`; add them at the end of `dll_test.c`:

```c file:memorymigration/memory_test/dll_test.c
// ... existing DllMigration tests ...

/* Test fixture: writes text where the builder would write current.txt. */
static bool WriteCurrent(String path, const char *text, Error *err)
{
    PlatformFile file = {0};
    return create_directory(S("out/engine_path_test"), err)
        && create_file(path, &file, err)
        && write_file(&file, text, strlen(text), err)
        && close_file(&file, err);
}

UTEST(EnginePath, ReadsWhatBuildWrote)
{
    Error err = {0};
    String current = S("out/engine_path_test/current.txt");
    ASSERT_TRUE_MSG(WriteCurrent(current, "out/engine/engine_3.so", &err), err.message);
    char dll_path[64];
    memset(dll_path, 0xCD, sizeof(dll_path));

    ASSERT_TRUE_MSG(read_engine_path(current, dll_path, sizeof(dll_path), &err), err.message);
    EXPECT_STREQ("out/engine/engine_3.so", dll_path);
}
```

`0xCD` fills the buffer first, so a missing terminator shows up as garbage after the path instead of passing by luck. The text is the same on every platform: the function doesn't care what the path means.

> [!failure] Red
> `Message : read_engine_path: not implemented`.

Open, read once, close, terminate:

```c file:memorymigration/memory/engine_host.c
// ... existing engine_instance_close ...

bool read_engine_path(String current_path, char *dll_path, size_t capacity, Error *err)
{
    PlatformFile file = {0};
    if (!open_file(current_path, &file, err)) {
        return false;
    }
    size_t bytes_read = 0;
    /* A path of a few dozen bytes arrives in one read on both platforms. */
    bool ok = read_file(&file, dll_path, capacity, &bytes_read, err);
    Error close_err = {0};
    if (!close_file(&file, &close_err) && ok) {
        *err = close_err;
        ok = false;
    }
    if (!ok) {
        return false;
    }
    dll_path[bytes_read] = '\0';
    return true;
}
```

> [!success] Green
> Passes.

That last line has a bug the first test can't see: if the file fills the whole buffer, `bytes_read == capacity` and the terminator lands one byte past the end. Use Lesson 04's real-storage trick so the red stays inside memory you own:

```c file:memorymigration/memory_test/dll_test.c
// ... existing EnginePath.ReadsWhatBuildWrote ...

UTEST(EnginePath, RejectsAPathThatDoesNotFit)
{
    Error err = {0};
    String current = S("out/engine_path_test/current.txt");
    ASSERT_TRUE_MSG(WriteCurrent(current, "out/engine/engine_3.so", &err), err.message);
    /* Real storage is 64 bytes; advertise 22, exactly the path with no room for its terminator. */
    char dll_path[64];

    EXPECT_FALSE(read_engine_path(current, dll_path, 22, &err));
    EXPECT_TRUE(strstr(err.message, "does not fit") != NULL);
}
```

> [!failure] Red
> `Expected : false` / `Actual : true`, then the message check. The function wrote its NUL at byte 22, which was inside the real 64.

A read that fills the buffer may have more behind it, and leaves no room for the terminator either way, so refuse it. Lesson 13's `read_schema` uses the same rule. Add the check between the read and the close:

```c file:memorymigration/memory/engine_host.c
    bool ok = read_file(&file, dll_path, capacity, &bytes_read, err);
    if (ok && bytes_read == capacity) {
        SET_ERROR(err, "read_engine_path: %.*s does not fit in %zu bytes",
                  (int)current_path.length, current_path.data, capacity);
        ok = false;
    }
    // ... existing close_file and !ok check ...
    /* bytes_read < capacity here, so the terminator fits. */
    dll_path[bytes_read] = '\0';
    return true;
```

> [!success] Green
> Save: both `EnginePath` tests pass.

A missing file needs no test of its own: `open_file` already fails with a message naming the path (Lesson 01 §4.4), and this function passes it on.

### 7.2 `host.c`

The host is the program you'll eventually ship next to the engine DLL. It owns the pages, loads the engine, and calls it every frame. It has no compiler in it and never starts `build.exe`: by the time the host runs, the DLL is already on disk. That's the same position the test program has been in since Lesson 14, which is why the tests could stand in for the host until now.

The prototype's `devenvlib.c` is still in the repository root. It was the DLL the old `devenv.c` loaded by hand, and the engine in `engine/` replaces it. Delete it, and any `devenvlib.dll`, `.lib`, `.exp`, or `.obj` it left in the root:

```bat
git rm devenvlib.c
```

Then write the host. If the root already has an empty `host.c`, this is what goes in it:

```c file:host.c
#include "memorymigration/memory/engine_host.h"
/* Only for ENGINE_CURRENT. The host links no builder code. */
#include "memorymigration/memory/builder.h"

#include <stdio.h>

typedef uint32_t (ENGINE_CALL *UpdateFn)(void *state);

int main(void)
{
    Error err = {0};
    char dll_path[256];
    if (!read_engine_path(S(ENGINE_CURRENT), dll_path, sizeof(dll_path), &err)) {
        printf("host: %s (no engine published yet; is devenv running?)\n", err.message);
        return 1;
    }

    PlatformPages pages = {0};
    /* 64 KB for the engine's layout snapshot. The engine's state gets its own reservation. */
    size_t bytes = 64u << 10;
    if (!reserve_pages(bytes, &pages, &err) || !commit_pages(&pages, bytes, &err)) {
        printf("host: %s\n", err.message);
        return 1;
    }
    Arena arena;
    arena_init(&arena, pages.base, pages.committed);

    EngineInstance engine = {0};
    if (!engine_instance_open(dll_path, &arena, &engine, &err)) {
        printf("host: %s: %s\n", dll_path, err.message);
        return 1;
    }
    UpdateFn update = (UpdateFn)library_symbol(&engine.module.library, "engine_update");
    if (update == NULL) {
        printf("host: %s has no engine_update\n", dll_path);
        engine_instance_close(&engine, &err);
        return 1;
    }

    printf("host: running %s\n", dll_path);
    for (int tick = 0; tick < 3; tick += 1) {
        uint32_t frame = update(engine.block.base);
        printf("host: frame %u\n", (unsigned)frame);
    }

    if (!engine_instance_close(&engine, &err)) {
        printf("host: %s\n", err.message);
        return 1;
    }
    release_pages(&pages);
    return 0;
}
```

What it does, in the order Lesson 18 will keep:

- **Find the engine** through `current.txt`, with `ENGINE_CURRENT` from `builder.h`, so the host and the builder can't disagree about where it is. `host.c` includes `builder.h` only for that macro. It never links `builder.c`: nothing in the host can build.
- **Open it** with Lesson 14's `engine_instance_open`: load, check the ABI version, reserve `ENGINE_RESERVE_BYTES` (32 GB of address space), commit `engine_state_size()`, call `engine_init`, and capture the live layout into `arena`. The 64 KB here is only for that layout snapshot.
- **Tick** through `engine_update`, cast from the generic `LibrarySymbol` to its real type (Lesson 14 §4.2). The host prints the number the engine returns; it never reads `frame` itself.
- **Close** the instance, which unloads the DLL and releases its pages, then release the host's own pages.

It ticks three times and exits. Lesson 18 turns the loop into "tick, sleep, look for a newly published engine, reload".
### 7.3 `host_compile_command` and `build_host`

The host is C99 like the tests: it never includes a generated layout. Its sources are `host.c`, the host library from Lesson 14, and the platform layer. `builder.c` isn't among them. Add the list to `builder.c` after the `ENGINE_COMPILE` macros:

```c file:memorymigration/memory/builder.c
// ... existing ENGINE_COMPILE ...

/* The host is plain C99 like the tests: it never includes a generated layout. */
#define HOST_SOURCES                \
    "host.c",                       \
    LIBRARY "engine_host.c",        \
    LIBRARY "layout_snapshot.c",    \
    LIBRARY "arena.c",              \
    PLATFORM_SOURCE

const char *const host_compile_command[] = {
#ifdef _WIN32
    "cl", "/nologo", "/std:c11", "/W4", "/Zi", "/Od",
    "/I", "memorymigration\\memory",
    "/Fo:out\\", "/Fd:out\\", "/Fe:" HOST_EXE,
#else
    "cc", "-std=c99", "-Wall", "-Wextra", "-pedantic", "-g",
    "-I", "memorymigration/memory",
    "-o", HOST_EXE,
#endif
    HOST_SOURCES
};
const size_t host_compile_command_count = sizeof(host_compile_command) / sizeof(host_compile_command[0]);
```

The flags are the test program's. Declare the list in `builder.h` next to the fixture declarations:

```c file:memorymigration/memory/builder.h
// ... existing fixture declarations ...
extern const char *const host_compile_command[];
extern const size_t host_compile_command_count;
```

In `build.c`, add `build_host` after `build_engine`. This is where §1's `rename_file` earns its place:

```c file:build.c
// ... existing build_engine ...

int build_host(Arena *arena)
{
    Error ignored = {0};
    String command = {0};
    if (!build_command(arena, host_compile_command, host_compile_command_count, &command)) {
        printf("build: the arena is too small for the host command\n");
        return 1;
    }
    /* Windows won't overwrite a running .exe but will rename it. Failing is fine: see the list below. */
    bool moved = rename_file(S(HOST_EXE), S(HOST_OLD), &ignored);
    if (run_step(command, "compiling the host") != 0) {
        /* Put the last good host back. */
        if (moved) {
            rename_file(S(HOST_OLD), S(HOST_EXE), &ignored);
        }
        return 1;
    }
    printf("build: host %s\n", HOST_EXE);
    return 0;
}
```

And in `main`, after the engine:

```c file:build.c
    // ... existing compile_tests and build_engine calls ...
    failed |= build_host(&arena);
    return failed;
}
```

Why ignoring the rename's result is right:

- **First build.** There is no `host.exe`, so the rename fails, and the linker creates one.
- **A host is running.** The rename works, and the linker writes a new `host.exe` beside the running `host.old.exe`. The running process doesn't notice.
- **The renamed host is still running at the next build.** The rename fails (`err=5`: `host.old.exe` is in use), but nothing runs from `host.exe` now, so the linker can overwrite it.
- **Anything else** is the linker's error to report.

A running host keeps running the build it started from. Close it and start it again to run a changed `host.c`.

> [!note] What was run for this section
> On Windows with MSVC, on a small stand-in program: linking over it while it ran failed with LNK1168; renaming it first and linking again succeeded; a third link, with the renamed program still running and the rename failing with `err=5`, succeeded. Not run: this `build_host`, a debugger attached to the host (it may hold `out\host.pdb` open), and POSIX.

> [!success] Checkpoint
> Save. The build now ends with `build: host out\host.exe`. Start the host by hand in another terminal:
>
> ```text
> > out\host.exe
> host: running out\engine\engine_2.dll
> host: frame 1
> host: frame 2
> host: frame 3
> ```
>
> POSIX: `out/host`. It exits 0. Your engine number is whatever `current.txt` says.

- **`host: open_file: ... current.txt ... (no engine published yet; is devenv running?)`**: no engine has been built since `out/` was cleaned. Start `devenv`, or save any source.
- **`host: out\engine\engine_1.dll: missing or incompatible engine ABI`**: the engine and host were compiled against different `engine_api.h` versions. Close the host and save: every build compiles both.
- **`host: ...: this fixture only describes a fixed layout`**: `#define ENGINE_LIVE_LAYOUT` is missing from the top of `engine.c`, or comes after the include.
- **Undefined `migrate_block` or another library function when linking the host**: your `engine_host.c` calls something outside `HOST_SOURCES`. Add that library file to the list.

## 8. What `devenv` runs now

Nothing in `devenv.c` changes for the new parts. On a settled change it still does three things, each only if the one before was green:

1. compile `build.c` (`COMPILE_BUILDER`),
2. run the builder, which now builds the tests, the engine DLL, and the host,
3. run the test program.

Two consequences of "everything, every time":

- **Every save publishes a new engine**, even a save to a test. A running host that reloads (Lesson 18) will reload identical code and keep its state.
- **A red engine or host keeps the tests from running**, because step 2 was red. The builder still prints every part's own result.

`devenv.c` itself isn't part of "everything". A running program can't replace itself, and you rebuild it rarely: stop it, run the bootstrap script, start it again.

> [!success] Checkpoint
> Save any source. One block shows the compiler's lines, `build: engine out\engine\engine_N.dll`, `build: host out\host.exe`, the test results, and `==== PASS ====`.

## 9. Why the engine compiles as C11 and everything else as C99

Every compile line in this repository says C99, except two: Lesson 14's fixture objects and DLLs, and now the engine. Both include a generated `memory_layout.inc`. Its `FIELD` and `REGION` macros measure alignment with `_Alignof`, which is C11 (Lesson 13 §5). C99 can measure alignment only with a probe struct (`offsetof(struct { char c; T t; }, t)`), and a macro can't declare a struct inside an initializer, which is where `FIELD` expands. Under `-std=c99 -pedantic`, clang says so for every row:

```text
out/generated/engine/memory_layout.inc:15:5: warning: '_Alignof' is a C11 extension [-Wc11-extensions]
```

So each translation unit that includes generated layout tables compiles as C11 (`-std=c11`; `cl` is always `/std:c11`, because it has no C99 mode). Everything else, the test program, the builder, and the host, stays C99 under `-pedantic`, which keeps the code *you* write portable to the strictest compiler the lessons assume. The code you wrote in `engine.c` itself is valid C99; only the generated part needs C11.

Mixing the two is safe because the language mode changes what the compiler *accepts*, not how it lays out a struct or calls a function. The host and the engine agree through `engine_api.h`'s plain C types and `ENGINE_CALL`, which mean the same thing in both modes.

## 10. Predict, then check

1. Save `memorymigration/memory/arena.h` without changing it. Which parts are rebuilt, and does the engine get a new number? (All of them, and yes. The builder never asks whether a file changed.)
2. With `current.txt` naming `engine_2`, delete `engine_1.dll`, then save. Which number does the build pick? (`engine_3`: only `current.txt` counts, not the files in the directory.)
3. Swap the order in `build_engine` so `current.txt` is written *before* the compile, then break `engine.c` and save. What does `out\host.exe` print? (`host: out\engine\engine_N.dll: load_library: ...` for a file that was never made: the host trusted a name the builder hadn't earned yet. Put the order back.)

## What you proved

- `rename_file` moves and replaces files on both platforms, and the builder uses it to relink `host.exe` while a host runs.
- `arena_printf`, `next_build_number`, `engine_build_command`, and `read_engine_path` are public and test-driven on their own.
- The engine build generates `out/generated/engine/` from `engine/engine.mem` in-process, compiles `engine_<N>.dll` with its own PDB, and only then writes `current.txt`; two builds give `engine_0` and `engine_1`, and a failed build leaves `current.txt` alone.
- The host build produces `host.exe`, which opens the engine `current.txt` names and ticks it. It links no builder code.
- `build.exe` builds everything, every time. Its only flag, `build_dll`, builds just the engine DLL.

What you haven't proved: the glue in `build_engine` and `build_host` has no unit tests, only the checkpoints above; nothing reloads yet; no running host has noticed a newly published engine; and nothing uses `build_dll` yet. Those are next.

**For Lesson 18.** The three programs meet through these pieces, as they are:

- `devenv` runs `build.exe build_dll` (the `BUILDER_EXE` macro plus the flag) through `run_process`. Exit status 0 means a new DLL exists and `current.txt` names it; 1 means it doesn't and `current.txt` is unchanged. A plain `build.exe` publishes an engine too.
- The host learns about a new engine from `current.txt` and nothing else: `read_engine_path(S(ENGINE_CURRENT), buffer, capacity, &err)` from `engine_host.h`. It may read while the builder is rewriting the file (§6.4), so it won't act on the first sighting of a new path.
- The engine exports `engine_update` as `uint32_t ENGINE_CALL engine_update(void *state)`, returning the new frame count.

**Next:** [18 · Reload pipeline](18-reload-pipeline-tutorial.md): the host notices the published path, loads V2 beside V1, migrates `frame` and `hp`, and swaps, or rolls back with V1 untouched. `devenv` triggers the build that publishes it.

## Sources and further reading

- Tsoding, [nob.h](https://github.com/tsoding/nob.h): read `NOB_GO_REBUILD_URSELF` and `nob_needs_rebuild`, the two ideas this builder leaves out, and compare them with §2.
- Microsoft, [`MoveFileExA`](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexa): `MOVEFILE_REPLACE_EXISTING`, and the note that the flag can't replace a directory.
- The Open Group, [`rename`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/rename.html): "If the link named by the new argument exists, it shall be removed and old renamed to new", atomically.
- Microsoft, [`LoadLibraryA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibrarya): the remarks on a module that's already loaded, which is why every engine build gets its own name.
- Microsoft, [`/PDB` (Use program database)](https://learn.microsoft.com/en-us/cpp/build/reference/pdb-use-program-database): where the linker puts the PDB, and its default name.
- WG14, [C99 draft N1256](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf): §7.19.6.12 for `vsnprintf`'s return value with a zero size, §7.15 for `va_start` and `va_end`, §6.10.3.2 for the `#` operator in `ENGINE_DLL`.
