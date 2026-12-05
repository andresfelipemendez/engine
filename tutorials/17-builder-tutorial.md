# 17 · Builder: build everything, or only the engine DLL

> [!info] What you'll accomplish
> 🏗️ **Build everything, every time**: one run of the builder compiles the test program, the engine DLL, and the host, `out/engine.exe`.
>
> 🚚 **Add** `rename_file` to the platform layer, because Windows lets you rename a running `.exe` or a file someone is reading, but not overwrite it.
>
> 🧬 **Build the engine DLL** under one fixed name: generate C from `engine/engine.mem` in-process, link it to `out/engine.tmp.dll`, and only then rename it over `out/engine.dll`.
>
> 🖥️ **Build the host**: compile `host.c` to `out/engine.exe`, the runtime program. It copies `out/engine.dll` to `out/engine_<pid>.dll`, a name only its process uses, opens the copy, ticks it three times, and prints its frame counter. It contains no build code.
>
> 🎚️ **Add** the builder's only flag, `build_dll`: build just the hot-reloaded engine DLL. You never type it; Lesson 18 makes `devenv` pass it.
>
> 🔴 **Test-drive** every decision on its own: `rename_file`, `copy_file`, `current_process_id`, the engine's compile command, and `engine_copy_path`.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [04](04-test-watch-tutorial.md) (the builder, the platform layer, arenas, the shared test arena, `build_command`, `watch_snapshot`, and `devenv`), [13](13-c-codegen-tutorial.md) through §6 (`generate_memory_file`, `read_schema`, `Text`, `write_text_file`), and [14](14-dll-migration-tutorial.md) through §5.3 (`engine_instance_open`, `ENGINE_EXPORT`, the `ENGINE_LIVE_LAYOUT` hook, and the `GENERATED`, `SLASH`, and `WITH_SNAPSHOT` macros in `builder.c`). Keep `devenv` running in the repository root: every build in this lesson is a save.

## Where this fits

The builder already does two jobs for `devenv`: it compiles the tests (Lesson 00), and it generates and compiles the fixture DLLs (Lesson 14). It can't be out of date, because `devenv` compiles `build.c` before every build.

Lesson 18's reload loop needs more than tests, and it needs them from three programs with separate jobs. When you save an engine source, `devenv` runs the builder. The builder generates the engine's code from its `.mem` schema, compiles a new engine DLL, and publishes it as `out/engine.dll`, the one file a host watches. A running host notices that the file changed and reloads. The host never runs the builder. This lesson builds the builder's part and the first, non-reloading host, in three parts:

1. **Groundwork (§1–§4).** `rename_file`, the rule for what one run builds, and a helper that runs one command.
2. **The engine DLL (§5–§6).** `engine/engine.mem` and `engine/engine.c`: a tiny game state, generated declarations, and the exports Lesson 14's host already knows how to call. The builder generates, links to a temporary name, then renames that over `out/engine.dll`. This is also the one part you can build alone, with `build_dll`.
3. **The host (§7).** `host.c` compiles to `out/engine.exe`, a small runtime program. It copies `out/engine.dll` to `out/engine_<pid>.dll` and opens the copy, so the builder can replace `engine.dll` while it runs. Lesson 18 adds reloading to it.

Here is every file this lesson touches:

| File | What changes | Compiled into |
| --- | --- | --- |
| `platform.h`, `msvc.c`, `posix.c` | `rename_file`, `copy_file`, `current_process_id` (new) | the test program, `build.exe`, `devenv.exe`, `engine.exe` |
| `memorymigration/memory/builder.h`, `builder.c` | output names, `engine_compile_command`, `host_compile_command` | the test program, `build.exe`, `devenv.exe` |
| `memorymigration/memory/engine_host.h`, `engine_host.c` | `engine_copy_path` (new) | the test program, `engine.exe` |
| `memorymigration/memory_test/platform_test.c`, `builder_test.c`, `dll_test.c` | the tests | the test program |
| `build.c` | `run_step`, `publish_engine`, `build_engine`, `build_host`, and the `build_dll` flag | `build.exe` |
| `engine/engine.mem`, `engine/engine.c` (new directory) | the engine's schema and code | `out/engine.dll` (POSIX `out/engine.so`) |
| `host.c` (written here), `devenvlib.c` (deleted) | the host | `out/engine.exe` (POSIX `out/engine`) |
| `devenv.c` | watches `engine/` too (§5) | `devenv.exe` (POSIX `devenv`), by the bootstrap script |

## 1. `rename_file`: move a file, even a running program

The builder builds everything on every save, and that includes the host, `engine.exe`, which may be running. It also replaces `engine.dll`, which a host may be reading at that moment (§6). The operating systems disagree about what that allows:

- **Windows** refuses to open a running executable for writing, so the linker can't overwrite `engine.exe` (LNK1168, or [LNK1104](https://learn.microsoft.com/en-us/cpp/error-messages/tool-errors/linker-tools-error-lnk1104), the error Lesson 04 met with the test program). It *does* let you rename it: the running image keeps working from its new name. [`MoveFileExA`](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexa) does the rename, and replaces an existing destination only when you pass `MOVEFILE_REPLACE_EXISTING`.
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

The builder renames each new engine over `out/engine.dll` (§6.2), and the host to `out/engine.old.exe` (§7.3), every time it builds, so from the second build on, the destination already exists:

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
2. **Compile** `engine/engine.c` to a temporary name, `out/engine.tmp.dll` (POSIX `out/engine.tmp.so`).
3. **Publish**: only if the compile succeeded, rename it over `out/engine.dll` (POSIX `out/engine.so`).

**One name, always.** Every build publishes the same file, `out/engine.dll`. That's the whole interface between the builder and a running host: the host watches that one file's time and reloads when it changes (Lesson 18). There's no build number to read and no index file to write.

**Why link to a temporary name first.** Linking straight to `engine.dll` would break three things:

- **A failed link deletes the old file.** MSVC's linker removes its output when it fails: after `LNK1120: 1 unresolved externals`, a DLL that was there before is gone. The last good engine has to survive a broken build.
- **A host could copy a half-written file.** The linker writes the DLL in pieces, and a host may look at it at any moment. `rename_file` replaces `engine.dll` in one step: a reader sees either the old complete file or the new complete one.
- **A reader would block the link.** Anyone who has `engine.dll` open makes the linker fail with `LNK1104`, and the host opens it four times a second to read its time. A rename can be retried; a link can't (§6.2).

**Why the host doesn't load `engine.dll` itself.** Windows keeps a loaded DLL's file open, so while a host had `engine.dll` loaded, nothing could replace it: `CopyFileA` over a loaded DLL fails with `err=32` (`ERROR_SHARING_VIOLATION`), and so does the linker. So the host never loads `engine.dll`. At startup it copies it to `out/engine_<pid>.dll`, a name only that process uses, and loads the copy (§7). On a reload it unloads its copy, copies the new `engine.dll` over it, and loads it again (Lesson 18). `engine.dll` stays free for the builder.

### 6.1 The names and the compile command

Add the output names to `builder.h`, next to `BUILDER_EXE` in each branch:

```c file:memorymigration/memory/builder.h
#ifdef _WIN32
// ... existing TEST_EXE, BUILDER_EXE ...
#define HOST_EXE "out\\engine.exe"
#define HOST_OLD "out\\engine.old.exe"
/* What the builder publishes, and the only engine file a host reads. */
#define ENGINE_DLL "out\\engine.dll"
/* What the linker writes; renamed over ENGINE_DLL only after it succeeded. */
#define ENGINE_TEMP "out\\engine.tmp.dll"
/* Each host loads its own copy, ENGINE_COPY_PREFIX <process id> DLL_EXTENSION. */
#define ENGINE_COPY_PREFIX "out\\engine_"
#define ENGINE_OBJ "out\\engine_obj\\"
/* Not out\engine.pdb: that is the name the linker gives engine.exe's own PDB. */
#define ENGINE_PDB "out\\engine_dll.pdb"
#define DLL_EXTENSION ".dll"
#else
// ... existing TEST_EXE, BUILDER_EXE ...
#define HOST_EXE "out/engine"
#define HOST_OLD "out/engine.old"
#define ENGINE_DLL "out/engine.so"
#define ENGINE_TEMP "out/engine.tmp.so"
#define ENGINE_COPY_PREFIX "out/engine_"
#define ENGINE_OBJ "out/engine_obj/"
#define DLL_EXTENSION ".so"
#endif
```

The host program is called `engine.exe`. Its role is still "the host": the program that owns the pages and loads the engine DLL. The two PDB names have to differ, because the linker names an executable's PDB after it: `engine.exe` gets `out\engine.pdb`, so the DLL takes `out\engine_dll.pdb`. The DLL's PDB name is fixed too. With raddbg attached to a host that reloaded twice, nothing held `engine_dll.pdb` open between builds. ENGINE_OBJ only holds the engine's object files on Windows, apart from the test program's in `out\`; on POSIX, `cc` writes no object files, and the directory stays empty.

The compile line follows Lesson 14's `FIXTURE_DLL`, with two differences: it links to `ENGINE_TEMP`, and `/Zi` (`-g`) is on, because this is the DLL you'll debug. Add the macros to `builder.c` after `fixture_dll_command_count` (they use `GENERATED`, `SLASH`, and `WITH_SNAPSHOT` from Lesson 14, which are defined above):

```c file:memorymigration/memory/builder.c
// ... existing fixture_dll_commands and fixture_dll_command_count ...

#define ENGINE_GENERATED GENERATED "engine"
#define ENGINE_SOURCES "engine" SLASH "engine.c " WITH_SNAPSHOT

/* C11 like the fixture DLLs: engine.c includes the generated layout. */
#ifdef _WIN32
#define ENGINE_COMPILE                                                         \
    "cl /nologo /std:c11 /W4 /Zi /LD -I memorymigration\\memory -I " ENGINE_GENERATED \
    " /Fo:" ENGINE_OBJ " /Fd:" ENGINE_OBJ " /Fe:" ENGINE_TEMP " " ENGINE_SOURCES    \
    " /link /PDB:" ENGINE_PDB
#else
#define ENGINE_COMPILE                                                         \
    "cc -std=c11 -Wall -Wextra -pedantic -g -shared -fPIC -I memorymigration/memory -I " ENGINE_GENERATED \
    " -o " ENGINE_TEMP " " ENGINE_SOURCES
#endif
```

Everything after `/link` goes to the linker. The command never changes from one build to the next, so it's one string. Give it a name the tests can see. Declare it at the end of `builder.h`:

```c file:memorymigration/memory/builder.h
// ... existing should_rebuild declaration ...
/* Compiles the engine to ENGINE_TEMP. build_engine renames that over ENGINE_DLL. */
extern const char *const engine_compile_command;
```

Define it in `builder.c` after the macros as an empty string for now, `const char *const engine_compile_command = "";`, and write the test that says what matters about it:

```c file:memorymigration/memory_test/builder_test.c
// ... existing Watch tests ...

UTEST(EngineBuild, LinksToTheTemporaryName)
{
    EXPECT_TRUE(strstr(engine_compile_command, ENGINE_TEMP) != NULL);
    /* Never the published name: a failed link deletes its output, and a host may be reading it. */
    EXPECT_TRUE(strstr(engine_compile_command, ENGINE_DLL) == NULL);
}
```

> [!failure] Red
> The first check fails: `Expected : true` / `Actual : false`.

```c file:memorymigration/memory/builder.c
const char *const engine_compile_command = ENGINE_COMPILE;
```

> [!success] Green
> Save: passes.

The second check passed on the empty string, so prove it can fail: change `" /Fe:" ENGINE_TEMP` to `" /Fe:" ENGINE_DLL` (POSIX: `" -o " ENGINE_DLL`). The second check goes red. Restore it. The names can't match by accident: `out\engine.dll` isn't part of `out\engine.tmp.dll` or `out\engine_dll.pdb`.

### 6.2 Wire the engine build

Add `publish_engine` and `build_engine` to `build.c` after `run_step`. Every decision in them is either a tested call or a rule from above; what's left is the order:

```c file:build.c
// ... existing run_step ...

/* Renames ENGINE_TEMP over ENGINE_DLL. Windows refuses while another process has ENGINE_DLL
   open, for example a host reading its time, so keep trying for about a second. */
bool publish_engine(Error *err)
{
    for (int attempt = 1;; attempt += 1) {
        if (rename_file(S(ENGINE_TEMP), S(ENGINE_DLL), err)) {
            return true;
        }
        if (attempt == 20) {
            return false;
        }
        sleep_ms(50);
    }
}

/* Generate, compile to the temporary name, then publish. Not unit-tested: glue over tested calls. */
int build_engine(Arena *arena)
{
    Error err = {0};
    /* create_directory isn't recursive; out/ already exists. */
    if (!create_directory(S(GENERATED), &err) || !create_directory(S(ENGINE_OBJ), &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    /* Scratch: nothing from generation is needed once the files are written. */
    Arena scratch = *arena;
    if (!generate_memory_file(&scratch, S("engine" SLASH "engine.mem"), S(ENGINE_GENERATED), &err)) {
        printf("build: engine.mem: %s\n", err.message);
        return 1;
    }
    if (run_step(String_cstr(engine_compile_command), "compiling the engine") != 0) {
        /* engine.dll wasn't touched: it is still the last good engine. */
        return 1;
    }
    /* Only now, after the compile succeeded, does engine.dll change, and in one step. */
    if (!publish_engine(&err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    printf("build: engine %s\n", ENGINE_DLL);
    return 0;
}
```

Notes on the glue:

- **Generation is in-process.** `generate_memory_file` is the function Lesson 13's acceptance tests call; it creates `out/generated/engine/` itself, as long as `out/generated/` exists. `Arena scratch = *arena;` is Lesson 14's trick: generation's working memory is reused by whatever comes next.
- **`String_cstr`** (from `engine_string.h`, used by Lesson 14's fixture loop) turns the C string into a `String` for `run_process`.
- **The retry is for readers, not for the linker.** On Windows, a rename over a file that someone has open fails with `err=5`, even when the reader opened it with `FILE_SHARE_DELETE`, as `open_file` does. A second try after the reader closed it succeeds. Lesson 18's host opens `engine.dll` for a moment four times a second to read its time, and an antivirus scanner may open every new DLL. Twenty tries 50 ms apart outlast both. On POSIX the first rename always works.
- **A failed build leaves `engine.tmp.dll` behind**, or nothing, if the link failed. The next build overwrites it. Nothing reads it.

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

**Checkpoint.** Save `build.c`, let it finish, then save `engine/engine.c`. Each save builds everything, so each ends with the engine:

```text
==== . changed ====
build.c
... the fixtures and the test program ...
engine.c
layout_snapshot.c
arena.c
Generating Code...
   Creating library out\engine.tmp.lib and object out\engine.tmp.exp
build: engine out\engine.dll
... the test run ...
==== PASS ====
```

Then look at what's on disk:

```text
> dir /b out\engine*
engine.dll
engine.tmp.exp
engine.tmp.ilk
engine.tmp.lib
engine_dll.pdb
engine_obj
```

There's one engine, however often you save. `engine.tmp.dll` itself is gone: it *became* `engine.dll`. The `.lib`, `.exp`, and `.ilk` keep the temporary name because the linker named them after its output; nothing reads them. On POSIX, `ls out/engine*` shows `engine.so` and the empty `engine_obj`, and macOS adds an `engine.tmp.so.dSYM` folder.

> [!failure] Checkpoint: a broken engine doesn't publish
> Run `dir out\engine.dll` and note its time. Delete the `;` after `memory->region_Game.frame += 1` in `engine.c` and save. The compiler's error, then `build: compiling the engine failed (exit code 2)` (clang: `exit code 1`), then `==== FAIL ====`. `dir out\engine.dll` shows the same time as before: the last good engine is untouched. Put the `;` back and save: the time changes.

`build_dll` runs the same `build_engine`. Nothing passes it yet; Lesson 18 §11 does.

**Common failures**

- **`build: engine.mem: could not read schema: ...`**: `engine/engine.mem` is missing or you're not in the repository root.
- **`build: engine.mem: invalid .mem schema`**: Lesson 13's parser rejected it. Compare it with the schema above; only `i32` and `u32` are types.
- **`build: rename_file: MoveFileExA("out\engine.tmp.dll", "out\engine.dll") failed, err=5`**: something held `engine.dll` open for more than a second: a program you opened it with, or a scanner. A host never does, because it loads a copy. Close the other program and save again.
- **`cannot open include file: 'memory_layout.inc'`**: the `-I` in `ENGINE_COMPILE` doesn't match where generation wrote. Both use `ENGINE_GENERATED`; check you didn't type the path twice.

## 7. The host build

### 7.1 `engine_copy_path`: a name only this process uses

The host's copy is named after its process, `out/engine_<pid>.dll`, so two hosts running at once never share a file, and neither shares one with the builder. Building the name needs two new platform calls first.

#### Copy a file: `copy_file`

Declare it after `rename_file`:

```c file:platform.h
// ... existing rename_file declaration ...
/* Replaces to if it exists. On Windows it fails while to is a loaded DLL. */
bool copy_file(String from, String to, Error *err);
```

Stub it in both platform files, as for `rename_file`, with `SET_ERROR(err, "copy_file: not implemented");`. The test reuses §1's fixture helpers:

```c file:memorymigration/memory_test/platform_test.c
// ... existing Files.RenameFileNamesAMissingSource ...

UTEST(Files, CopyFileCopiesIt)
{
    Error err = {0};
    String from = S(TEST_DIR "/copy_from.txt");
    String to = S(TEST_DIR "/copy_to.txt");
    /* An earlier run left to behind; this test is about a destination that doesn't exist. */
    Error ignored = {0};
    delete_file(to, &ignored);
    ASSERT_TRUE_MSG(write_test_file(from, "hp 37", &err), err.message);

    ASSERT_TRUE_MSG(copy_file(from, to, &err), err.message);

    char text[16] = {0};
    EXPECT_TRUE_MSG(read_test_file(to, text, sizeof(text), &err), err.message);
    EXPECT_STREQ("hp 37", text);
    /* A copy, not a move: from is still there. */
    EXPECT_TRUE_MSG(read_test_file(from, text, sizeof(text), &err), err.message);
}
```

> [!failure] Red
> `Message : copy_file: not implemented`.

On Windows, [`CopyFileA`](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-copyfilea) does it. Its third argument is "fail if it exists"; pass `TRUE` for now, as §1.1 left out the replace flag:

```c file:msvc.c
bool copy_file(String from, String to, Error *err)
{
    char native_from[MAX_PATH];
    char native_to[MAX_PATH];
    if (!platform_path(from, native_from, sizeof(native_from), err) ||
        !platform_path(to, native_to, sizeof(native_to), err)) {
        return false;
    }

    if (!CopyFileA(native_from, native_to, TRUE)) {
        SET_ERROR(err, "copy_file: CopyFileA(\"%.*s\", \"%.*s\") failed, err=%lu",
                  (int)from.length, from.data, (int)to.length, to.data, GetLastError());
        return false;
    }
    return true;
}
```

POSIX has no copy call, so `posix.c` reads and writes. It doesn't write into `to` directly: overwriting a file in place changes the pages of every process that has it mapped, and a process that still maps an old engine there would crash (`SIGBUS`) when it touched a page that shrank away. So it writes a new file beside `to` and renames it over `to`, which gives the name a new file and leaves anyone still mapping the old one with the old one:

```c file:posix.c
bool copy_file(String from, String to, Error *err)
{
    char native_from[PATH_MAX];
    char native_to[PATH_MAX];
    char native_temp[PATH_MAX];
    if (!platform_path(from, native_from, sizeof(native_from), err) ||
        !platform_path(to, native_to, sizeof(native_to), err)) {
        return false;
    }
    int length = snprintf(native_temp, sizeof(native_temp), "%s.tmp", native_to);
    if ((length < 0) || ((size_t)length >= sizeof(native_temp))) {
        SET_ERROR(err, "copy_file: \"%.*s.tmp\" is too long", (int)to.length, to.data);
        return false;
    }

    int in = open(native_from, O_RDONLY);
    if (in < 0) {
        SET_ERROR(err, "copy_file: open(\"%.*s\") failed: %s", (int)from.length, from.data, strerror(errno));
        return false;
    }
    /* Executable, so a copied shared library stays loadable. */
    int out = open(native_temp, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (out < 0) {
        SET_ERROR(err, "copy_file: open(\"%.*s.tmp\") failed: %s", (int)to.length, to.data, strerror(errno));
        close(in);
        return false;
    }
    bool ok = true;
    char buffer[64 * 1024];
    for (;;) {
        ssize_t got = read(in, buffer, sizeof(buffer));
        if (got == 0) {
            break;
        }
        if ((got < 0) && (errno == EINTR)) {
            continue;
        }
        if (got < 0) {
            SET_ERROR(err, "copy_file: read(\"%.*s\") failed: %s", (int)from.length, from.data, strerror(errno));
            ok = false;
            break;
        }
        /* write may take fewer bytes than offered. */
        for (ssize_t done = 0; ok && (done < got);) {
            ssize_t put = write(out, buffer + done, (size_t)(got - done));
            if ((put < 0) && (errno == EINTR)) {
                continue;
            }
            if (put < 0) {
                SET_ERROR(err, "copy_file: write(\"%.*s.tmp\") failed: %s", (int)to.length, to.data, strerror(errno));
                ok = false;
            } else {
                done += put;
            }
        }
        if (!ok) {
            break;
        }
    }
    close(in);
    if ((close(out) != 0) && ok) {
        SET_ERROR(err, "copy_file: close(\"%.*s.tmp\") failed: %s", (int)to.length, to.data, strerror(errno));
        ok = false;
    }
    /* Only a complete copy gets the name. */
    if (ok && (rename(native_temp, native_to) != 0)) {
        SET_ERROR(err, "copy_file: rename(\"%.*s.tmp\", \"%.*s\") failed: %s",
                  (int)to.length, to.data, (int)to.length, to.data, strerror(errno));
        ok = false;
    }
    if (!ok) {
        unlink(native_temp);
    }
    return ok;
}
```

`open`, `read`, `write`, `close`, and `unlink` come from `<fcntl.h>` and `<unistd.h>`; add whichever of the two `posix.c` doesn't include yet. The 64 KB buffer is on the stack, which every platform these lessons target allows.

> [!success] Green
> Save: `Files.CopyFileCopiesIt` passes on both platforms.

Now the case the host lives in: every reload copies over the copy it made last time.

```c file:memorymigration/memory_test/platform_test.c
// ... existing Files.CopyFileCopiesIt ...

UTEST(Files, CopyFileReplacesTheDestination)
{
    Error err = {0};
    String from = S(TEST_DIR "/copy_new.txt");
    String to = S(TEST_DIR "/copy_old.txt");
    ASSERT_TRUE_MSG(write_test_file(to, "V1", &err), err.message);
    ASSERT_TRUE_MSG(write_test_file(from, "V2", &err), err.message);

    ASSERT_TRUE_MSG(copy_file(from, to, &err), err.message);

    char text[16] = {0};
    EXPECT_TRUE_MSG(read_test_file(to, text, sizeof(text), &err), err.message);
    EXPECT_STREQ("V2", text);
}
```

> [!failure] Red (Windows)
> ```text
>    Message : copy_file: CopyFileA("out/platform_test/copy_new.txt", "out/platform_test/copy_old.txt") failed, err=80
> ```
>
> 80 is `ERROR_FILE_EXISTS`.

Pass `FALSE`, with the comment:

```c file:msvc.c
    /* FALSE: replace an existing to. TRUE fails with ERROR_FILE_EXISTS. */
    if (!CopyFileA(native_from, native_to, FALSE)) {
```

> [!success] Green
> Save: both `CopyFile` tests pass.

On POSIX the test passes on its first run, because `rename` replaces by definition (§1.2).

One more, for the message the host prints when there's no engine yet:

```c file:memorymigration/memory_test/platform_test.c
// ... existing Files.CopyFileReplacesTheDestination ...

UTEST(Files, CopyFileNamesAMissingSource)
{
    Error err = {0};

    EXPECT_FALSE(copy_file(S(TEST_DIR "/never_created.txt"), S(TEST_DIR "/anywhere.txt"), &err));
    EXPECT_TRUE(strstr(err.message, "never_created.txt") != NULL);
}
```

It passes at once. Mutation check: delete the `SET_ERROR` in your platform's failure branch (Windows: after `CopyFileA`; POSIX: after the first `open`). The `strstr` check goes red. Restore it.

#### Know your own process id: `current_process_id`

```c file:platform.h
// ... existing copy_file declaration ...
/* This process's id, the number a debugger and the task manager show. */
uint64_t current_process_id(void);
```

Stub it to `return 0;` in both files. Process ids are never 0 for a program you start: 0 is the idle process on Windows and the scheduler on Linux. So that's what the test can say without knowing the answer:

```c file:memorymigration/memory_test/platform_test.c
// ... existing Files.CopyFileNamesAMissingSource ...

UTEST(Process, KnowsItsOwnId)
{
    const uint64_t id = current_process_id();

    EXPECT_NE((uint64_t)0, id);
    EXPECT_EQ(id, current_process_id());
}
```

> [!failure] Red
> `Expected : ((uint64_t)0) != (id)` / `Actual : 0 vs 0`.

```c file:msvc.c
uint64_t current_process_id(void)
{
    return (uint64_t)GetCurrentProcessId();
}
```

```c file:posix.c
uint64_t current_process_id(void)
{
    return (uint64_t)getpid();
}
```

`getpid` is in `<unistd.h>`. Both ids fit in 32 bits today; `uint64_t` is the type Lesson 19's `PlatformProcess.id` uses, so they print the same way.

> [!success] Green
> Save: `Process.KnowsItsOwnId` passes.

#### The name

The host's copy belongs to the host, so the function goes in the host library, `engine_host.c`, which the tests also compile. Declare it at the end of `engine_host.h`:

```c file:memorymigration/memory/engine_host.h
// ... existing engine_instance_close declaration ...
/* Formats this process's copy of the engine, ENGINE_COPY_PREFIX <process_id> DLL_EXTENSION,
   terminated for load_library. */
bool engine_copy_path(uint64_t process_id, char *out, size_t capacity, Error *err);
```

Stub it with `SET_ERROR(err, "engine_copy_path: not implemented"); return false;`. Add the tests at the end of `dll_test.c`:

```c file:memorymigration/memory_test/dll_test.c
// ... existing DllMigration tests ...

UTEST(EngineCopy, NamesTheCopyAfterTheProcess)
{
    Error err = {0};
    char path[64];
    memset(path, 0xCD, sizeof(path));

    ASSERT_TRUE_MSG(engine_copy_path(4321, path, sizeof(path), &err), err.message);
#ifdef _WIN32
    EXPECT_STREQ("out\\engine_4321.dll", path);
#else
    EXPECT_STREQ("out/engine_4321.so", path);
#endif
}
```

`0xCD` fills the buffer first, so a missing terminator shows up as garbage after the name instead of passing by luck. The expected names are spelled out instead of built from the macros, so the test also catches a wrong macro.

> [!failure] Red
> `Message : engine_copy_path: not implemented`.

`snprintf` does the work. `engine_host.c` takes the names from `builder.h`, the same header `host.c` includes for them; it uses only the macros, and links no builder code:

```c file:memorymigration/memory/engine_host.c
// ... existing includes ...
/* Only for ENGINE_COPY_PREFIX and DLL_EXTENSION. */
#include "builder.h"
#include <stdio.h>

// ... existing engine_instance_close ...

bool engine_copy_path(uint64_t process_id, char *out, size_t capacity, Error *err)
{
    (void)err;
    snprintf(out, capacity, ENGINE_COPY_PREFIX "%llu" DLL_EXTENSION, (unsigned long long)process_id);
    return true;
}
```

`%llu` with an `unsigned long long` argument is the C99 way to print a 64-bit number; MSVC has supported it since Visual Studio 2015.

> [!success] Green
> Passes.

`snprintf` never writes past `capacity`, but it cuts the name short without saying so, and a cut-off name would load some other file or none. Use Lesson 04's real-storage trick:

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineCopy.NamesTheCopyAfterTheProcess ...

UTEST(EngineCopy, RejectsANameThatDoesNotFit)
{
    Error err = {0};
    /* Real storage is 64 bytes; advertise 8, far fewer than the name needs. */
    char path[64];

    EXPECT_FALSE(engine_copy_path(4321, path, 8, &err));
    EXPECT_TRUE(strstr(err.message, "does not fit") != NULL);
}
```

> [!failure] Red
> `Expected : false` / `Actual : true`, then the message check.

[`snprintf`](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) returns the length it *would* have written (C99 §7.19.6.5). If that's `capacity` or more, the terminator didn't fit either:

```c file:memorymigration/memory/engine_host.c
bool engine_copy_path(uint64_t process_id, char *out, size_t capacity, Error *err)
{
    int length = snprintf(out, capacity, ENGINE_COPY_PREFIX "%llu" DLL_EXTENSION,
                          (unsigned long long)process_id);
    if ((length < 0) || ((size_t)length >= capacity)) {
        SET_ERROR(err, "engine_copy_path: the name does not fit in %zu bytes", capacity);
        return false;
    }
    return true;
}
```

> [!success] Green
> Save: both `EngineCopy` tests pass.

**Checkpoint.** Save: every test passes.

### 7.2 `host.c`

The host is the program you'll eventually ship next to the engine DLL. It owns the pages, loads the engine, and calls it every frame. It has no compiler in it and never starts `build.exe`: by the time the host runs, `engine.dll` is already on disk. That's the same position the test program has been in since Lesson 14, which is why the tests could stand in for the host until now.

The prototype's `devenvlib.c` is still in the repository root. It was the DLL the old `devenv.c` loaded by hand, and the engine in `engine/` replaces it. Delete it, and any `devenvlib.dll`, `.lib`, `.exp`, or `.obj` it left in the root:

```bat
git rm devenvlib.c
```

Then write the host. If the root already has an empty `host.c`, this is what goes in it:

```c file:host.c
#include "memorymigration/memory/engine_host.h"
/* Only for ENGINE_DLL. The host links no builder code. */
#include "memorymigration/memory/builder.h"

#include <stdio.h>

typedef uint32_t (ENGINE_CALL *UpdateFn)(void *state);

int main(void)
{
    Error err = {0};
    /* Load a copy that only this process uses, so the builder can replace engine.dll meanwhile. */
    char copy_path[256];
    if (!engine_copy_path(current_process_id(), copy_path, sizeof(copy_path), &err)) {
        printf("host: %s\n", err.message);
        return 1;
    }
    if (!copy_file(S(ENGINE_DLL), String_cstr(copy_path), &err)) {
        printf("host: %s (no engine built yet; is devenv running?)\n", err.message);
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
    if (!engine_instance_open(copy_path, &arena, &engine, &err)) {
        printf("host: %s: %s\n", copy_path, err.message);
        return 1;
    }
    UpdateFn update = (UpdateFn)library_symbol(&engine.module.library, "engine_update");
    if (update == NULL) {
        printf("host: %s has no engine_update\n", copy_path);
        engine_instance_close(&engine, &err);
        return 1;
    }

    printf("host: running %s as %s\n", ENGINE_DLL, copy_path);
    for (int tick = 0; tick < 3; tick += 1) {
        uint32_t frame = update(engine.block.base);
        printf("host: frame %u\n", (unsigned)frame);
    }

    if (!engine_instance_close(&engine, &err)) {
        printf("host: %s\n", err.message);
        return 1;
    }
    /* Nothing has the copy loaded now. */
    Error ignored = {0};
    delete_file(String_cstr(copy_path), &ignored);
    release_pages(&pages);
    return 0;
}
```

What it does, in the order Lesson 18 will keep:

- **Copy the engine.** `ENGINE_DLL` comes from `builder.h`, so the host and the builder can't disagree about where it is. `host.c` includes `builder.h` only for that macro. It never links `builder.c`: nothing in the host can build. The copy is `out\engine_<pid>.dll`; the `engine.dll` the builder writes is never loaded by anyone.
- **Open the copy** with Lesson 14's `engine_instance_open`: load, check the ABI version, reserve `ENGINE_RESERVE_BYTES` (32 GB of address space), commit `engine_state_size()`, call `engine_init`, and capture the live layout into `arena`. The 64 KB here is only for that layout snapshot.
- **Tick** through `engine_update`, cast from the generic `LibrarySymbol` to its real type (Lesson 14 §4.2). The host prints the number the engine returns; it never reads `frame` itself.
- **Close** the instance, which unloads the DLL and releases its pages. Then delete the copy, which nothing holds any more, and release the host's own pages. A host that crashes or is stopped with Ctrl+C leaves its `engine_<pid>.dll` behind; delete those whenever no host runs.

It ticks three times and exits. Lesson 18 turns the loop into "tick, sleep, look at `engine.dll`'s time, reload".

### 7.3 `host_compile_command` and `build_host`

The host is C99 like the tests: it never includes a generated layout. Its sources are `host.c`, the host library from Lesson 14, and the platform layer. `builder.c` isn't among them. Add the list to `builder.c` after `engine_compile_command`:

```c file:memorymigration/memory/builder.c
// ... existing engine_compile_command ...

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

In `build.c`, add `build_host` after `build_engine`. This is where §1's `rename_file` earns its place a second time:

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

- **First build.** There is no `engine.exe`, so the rename fails, and the linker creates one.
- **A host is running.** The rename works, and the linker writes a new `engine.exe` beside the running `engine.old.exe`. The running process doesn't notice.
- **The renamed host is still running at the next build.** The rename fails (`err=5`: `engine.old.exe` is in use), but nothing runs from `engine.exe` now, so the linker can overwrite it.
- **Anything else** is the linker's error to report.

A running host keeps running the build it started from. Close it and start it again to run a changed `host.c`. That's the difference between the two programs the builder makes: the host is replaced by restarting it, the engine by reloading it.

> [!note] What was run for this section
> On Windows with MSVC, on a small stand-in program: linking over it while it ran failed with LNK1168; renaming it first and linking again succeeded; a third link, with the renamed program still running and the rename failing with `err=5`, succeeded. In a separate scratch program called `engine.exe`: it copied `engine.dll` to `engine_<pid>.dll` and loaded the copy, and two rebuilds that linked to `engine.tmp.dll` and renamed it over `engine.dll` succeeded while it ran, with and without raddbg attached. `CopyFileA` behaved as described (`err=32` over a loaded DLL, `err=80` with "fail if it exists", `err=2` for a missing source). The POSIX `copy_file` body was compiled with `-Wall -Wextra -pedantic` and run in WSL (Ubuntu, gcc 13) as a standalone function. Not run: this `build_host`, `build_engine`, `engine_copy_path`, the tests above inside your test program, and macOS.

> [!success] Checkpoint
> Save. The build now ends with `build: host out\engine.exe`. Start the host by hand in another terminal:
>
> ```text
> > out\engine.exe
> host: running out\engine.dll as out\engine_84500.dll
> host: frame 1
> host: frame 2
> host: frame 3
> ```
>
> POSIX: `out/engine`. It exits 0, and `out\engine_84500.dll` is gone again. Your process id differs on every run.

- **`host: copy_file: CopyFileA("out\engine.dll", ...) failed, err=2 (no engine built yet; is devenv running?)`**: no engine has been built since `out/` was cleaned. Start `devenv`, or save any source.
- **`host: out\engine_84500.dll: missing or incompatible engine ABI`**: the engine and host were compiled against different `engine_api.h` versions. Close the host and save: every build compiles both.
- **`host: ...: this fixture only describes a fixed layout`**: `#define ENGINE_LIVE_LAYOUT` is missing from the top of `engine.c`, or comes after the include.
- **Undefined `migrate_block` or another library function when linking the host**: your `engine_host.c` calls something outside `HOST_SOURCES`. Add that library file to the list.
- **`'engine.exe' is not recognized`** or **Visual Studio's `devenv` opens instead**: type the path, `out\engine.exe`, from the repository root.

## 8. What `devenv` runs now

Nothing in `devenv.c` changes for the new parts. On a settled change it still does three things, each only if the one before was green:

1. compile `build.c` (`COMPILE_BUILDER`),
2. run the builder, which now builds the tests, the engine DLL, and the host,
3. run the test program.

Two consequences of "everything, every time":

- **Every save publishes the engine again**, even a save to a test: `out\engine.dll` gets a new time. A running host that reloads (Lesson 18) will reload identical code and keep its state.
- **A red engine or host keeps the tests from running**, because step 2 was red. The builder still prints every part's own result.

`devenv.c` itself isn't part of "everything". A running program can't replace itself, and you rebuild it rarely: stop it, run the bootstrap script, start it again.

> [!success] Checkpoint
> Save any source. One block shows the compiler's lines, `build: engine out\engine.dll`, `build: host out\engine.exe`, the test results, and `==== PASS ====`.

## 9. Why the engine compiles as C11 and everything else as C99

Every compile line in this repository says C99, except two: Lesson 14's fixture objects and DLLs, and now the engine. Both include a generated `memory_layout.inc`. Its `FIELD` and `REGION` macros measure alignment with `_Alignof`, which is C11 (Lesson 13 §5). C99 can measure alignment only with a probe struct (`offsetof(struct { char c; T t; }, t)`), and a macro can't declare a struct inside an initializer, which is where `FIELD` expands. Under `-std=c99 -pedantic`, clang says so for every row:

```text
out/generated/engine/memory_layout.inc:15:5: warning: '_Alignof' is a C11 extension [-Wc11-extensions]
```

So each translation unit that includes generated layout tables compiles as C11 (`-std=c11`; `cl` is always `/std:c11`, because it has no C99 mode). Everything else, the test program, the builder, and the host, stays C99 under `-pedantic`, which keeps the code *you* write portable to the strictest compiler the lessons assume. The code you wrote in `engine.c` itself is valid C99; only the generated part needs C11.

Mixing the two is safe because the language mode changes what the compiler *accepts*, not how it lays out a struct or calls a function. The host and the engine agree through `engine_api.h`'s plain C types and `ENGINE_CALL`, which mean the same thing in both modes.

## 10. Predict, then check

1. Save `memorymigration/memory/arena.h` without changing it. Which parts are rebuilt, and does `out\engine.dll` change? (All of them, and yes: it gets a new time. The builder never asks whether a file changed.)
2. Make the *link* fail, not the compile: add `int missing(void);` above `engine_update` in `engine.c` and `missing();` as the first line of its body, and save. Every file compiles; the linker reports `LNK2019` and `LNK1120`. Does `out\engine.dll` keep its time? (Yes: `build_engine` stops at `run_step` and never publishes. This is the case the temporary name is for. MSVC's linker deletes its output when it fails, so a command that linked straight to `engine.dll` would have deleted the last good engine. Remove the two lines.)
3. Run `out\engine.exe` twice at once, from two terminals, and save while both run. Could the builder publish? (Yes. Each host loaded its own `engine_<pid>.dll`; nobody has `engine.dll` loaded.)

## What you proved

- `rename_file` moves and replaces files on both platforms, and the builder uses it twice: to relink `engine.exe` while a host runs, and to publish `engine.dll` in one step.
- `copy_file` and `current_process_id` give each host a private copy of the engine, named by `engine_copy_path`.
- The engine build generates `out/generated/engine/` from `engine/engine.mem` in-process, links `out/engine.tmp.dll`, and only then renames it over `out/engine.dll`. A failed build leaves `engine.dll` alone.
- The host build produces `out/engine.exe`, which copies `engine.dll` to `engine_<pid>.dll`, opens the copy, and ticks it. It links no builder code.
- `build.exe` builds everything, every time. Its only flag, `build_dll`, builds just the engine DLL.

What you haven't proved: the glue in `build_engine` and `build_host` has no unit tests, only the checkpoints above; nothing reloads yet; no running host has noticed a new `engine.dll`; and nothing uses `build_dll` yet. Those are next.

**For Lesson 18.** The three programs meet through these pieces, as they are:

- `devenv` runs `build.exe build_dll` (the `BUILDER_EXE` macro plus the flag) through `run_process`. Exit status 0 means `ENGINE_DLL` was replaced by a new build; 1 means it wasn't touched. A plain `build.exe` publishes the engine too.
- The host learns about a new engine from `ENGINE_DLL`'s time and nothing else: Lesson 01's `file_time`. The file it loads is its own copy, `engine_copy_path(current_process_id(), ...)`, made with `copy_file`.
- The engine exports `engine_update` as `uint32_t ENGINE_CALL engine_update(void *state)`, returning the new frame count.

**Next:** [18 · Reload pipeline](18-reload-pipeline-tutorial.md): the host notices that `engine.dll` changed, snapshots the old layout and state, unloads its copy, copies the new `engine.dll` over it, loads it, reads the new layout, and migrates `frame` and `hp` itself. `devenv` triggers the build that publishes it.

## Sources and further reading

- Tsoding, [nob.h](https://github.com/tsoding/nob.h): read `NOB_GO_REBUILD_URSELF` and `nob_needs_rebuild`, the two ideas this builder leaves out, and compare them with §2.
- Microsoft, [`MoveFileExA`](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexa): `MOVEFILE_REPLACE_EXISTING`, and the note that the flag can't replace a directory.
- Microsoft, [`CopyFileA`](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-copyfilea): the `bFailIfExists` argument.
- The Open Group, [`rename`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/rename.html): "If the link named by the new argument exists, it shall be removed and old renamed to new", atomically.
- Microsoft, [`LoadLibraryA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibrarya): the remarks on a module that's already loaded, one of the reasons the host loads a copy under its own name.
- Microsoft, [`GetCurrentProcessId`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getcurrentprocessid) and The Open Group, [`getpid`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/getpid.html).
- Microsoft, [`/PDB` (Use program database)](https://learn.microsoft.com/en-us/cpp/build/reference/pdb-use-program-database): where the linker puts the PDB, and its default name.
- WG14, [C99 draft N1256](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf): §7.19.6.5 for `snprintf`'s return value.
