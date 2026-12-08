# 19 · `devenv`: bring up the whole development environment

> [!info] What you'll accomplish
> 🚀 **Start** one program, `.\devenv.exe`, and get the whole environment: your text editor, a running host, and the RAD Debugger attached to it.
>
> 🧵 **Test-drive** `start_process`, the platform call that starts a program without waiting for it.
>
> 🐞 **Attach** raddbg to the host by process id, and confirm the attach with the operating system instead of trusting an exit status.
>
> 🔁 **Recover**: close or crash the host, save an engine source, and `devenv` brings it back with the debugger attached.
>
> 🪶 **Keep it lean**: this is Lesson 18's `devenv.c` plus three small functions.

**Prerequisites.** Finish [18 · Reload pipeline](18-reload-pipeline-tutorial.md): `.\devenv.exe` builds the engine DLL on save, and `out\engine.exe`, the host, reloads it whenever `out\engine.dll` changes. `raddbg.exe` is in the repository root, with your settings in `raddbg/engine.raddbg_user`. Run every command from the repository root.

## Where this fits

Until now you opened the environment by hand: a terminal for `devenv`, another for `host`, an editor, a debugger. `devenv` has grown since Lesson 00; this is its last missing job:

| Job | Since | What it does |
| --- | --- | --- |
| Compiler paths | Lesson 00 | make `cl` available to everything it starts, without `vcvars64.bat` |
| Watch | Lessons 00, 04, and 18 | source changed → `build.exe` → call the tests; engine changed → `build.exe build_dll` |
| Launch | this lesson | open the editor, start the host `engine.exe`, open raddbg and attach it to the host |

What doesn't change is the reload. `devenv` starts the host process, and that's all. It never tells the host to reload, never loads the engine DLL, and never touches engine state. You can still start `out\engine.exe` by hand, with no `devenv` at all.

![devenv.exe watches source files and runs build.exe, the only program that runs a compiler. build.exe links out/engine_build_<unixtime>.dll, with its own PDB, and renames the DLL over out/engine.dll. devenv.exe also opens the text editor, starts engine.exe, and opens raddbg attached to it. At startup engine.exe copies engine.dll to engine_pid.dll and loads the copy. When engine.dll gets a new time, engine.exe snapshots the old layout and state, unloads engine_pid.dll, copies engine.dll over it, loads it, reads the new layout, and migrates the state itself.](diagrams/dev-loop-programs.svg)

The host does the whole reload by itself, exactly as Lesson 18's tests assert:

1. **At startup**, `engine.exe` copies `out\engine.dll` to `out\engine_<pid>.dll`, a name only its process uses, and loads the copy. Nobody ever loads `engine.dll`, so the builder can always replace it.
2. **Four times a second** it reads `engine.dll`'s time. The builder links to `engine_build_<unixtime>.dll`, with a PDB of the same name, and renames the DLL over `engine.dll` only after a green build, so a new time always means a complete, working build.
3. **On a new time** it snapshots the running engine's layout and state bytes, unloads `engine_<pid>.dll`, copies the new `engine.dll` over it, loads it, and reads the new engine's layout.
4. **The host** plans the migration from the two layouts and copies the fields from the snapshot into the same block. The new engine only initializes its own defaults; it never migrates anything.
5. **If the new build is refused**, the host puts the old bytes back, keeps the old layout, and pauses until the next `engine.dll`.

The debugger doesn't change any of this. It's attached to the process, not to a file, so it follows the host through every unload and load.

"Attached to the engine" means attached to `engine.exe`, the host. The engine is a DLL, so it has no process of its own: it runs inside the host. Attaching to the host gives you the engine's source, breakpoints, and state, across reloads.

| File | What changes | Compiled into |
| --- | --- | --- |
| `platform.h`, `msvc.c`, `posix.c` | `start_process` and three small functions around it | every program |
| `memory/builder.h`, `builder.c` | `arena_printf`, `debugger_attach_command`, debugger names | the test program, `build.exe`, `devenv.exe` |
| `memory_test/platform_test.c`, `builder_test.c` | the tests | the test program |
| `devenv.c` | launch, attach, recover | `devenv.exe` |

`host.c` and `reload.c` don't change. Neither does any reload test.

## 1. Start a program without waiting

`run_process` (Lesson 01) waits for its child, which is right for a compiler and useless for a program that runs all day. Declare the other kind in `platform.h`, after `run_process`:

```c file:platform.h
// ... existing run_process declaration ...

typedef enum {
    PROCESS_SHARES_CONSOLE, /* its output goes where ours goes; Ctrl+C reaches both */
    PROCESS_OWN_CONSOLE     /* Windows: a new console window; POSIX: a new process group */
} ProcessConsole;

/* A started program. All zero means "none". Windows keeps the handle open so the id can't be reused. */
typedef struct {
    uint64_t id;
    void *native;
} PlatformProcess;

/* Starts a program and returns without waiting for it. */
bool start_process(String command_line, ProcessConsole console, PlatformProcess *out, Error *err);
bool process_is_running(PlatformProcess *process);
/* Windows only; always false on POSIX. */
bool process_has_debugger(const PlatformProcess *process);
/* Forgets the process without stopping it. */
void close_process(PlatformProcess *process);
```

**Why a console choice.** Ctrl+C goes to every process that shares the console. The host gets its own, so stopping `devenv` doesn't stop the host, and the host's frame lines don't mix with test results.

Stub all four in `msvc.c` and `posix.c`: the `bool` ones return `false`, with `(void)` casts and `SET_ERROR(err, "start_process: not implemented")` in the first.

### 1.1 It returns while the child runs

```c file:memory_test/platform_test.c
// ... existing Process tests ...

#ifdef _WIN32
#define SLEEP_2 "cmd /c ping -n 3 127.0.0.1 >nul"
#else
#define SLEEP_2 "sleep 2"
#endif

UTEST(Process, StartProcessDoesNotWait)
{
    Error err = {0};
    PlatformProcess process = {0};
    ASSERT_TRUE_MSG(start_process(S(SLEEP_2), PROCESS_SHARES_CONSOLE, &process, &err), err.message);
    EXPECT_TRUE(process.id != 0);
    EXPECT_TRUE(process_is_running(&process));
    EXPECT_FALSE(process_has_debugger(&process));
    close_process(&process);
    /* Forgotten, not stopped: the child finishes on its own. */
    EXPECT_FALSE(process_is_running(&process));
}
```

> [!failure] Red
> `Message : start_process: not implemented`.

```c file:msvc.c
// ... existing run_process ...

bool start_process(String command_line, ProcessConsole console, PlatformProcess *out, Error *err)
{
    *out = (PlatformProcess){0};
    char command[32767];
    if (!copy_native_text(command_line, CHAR_BUFFER(command), err)) {
        return false;
    }

    STARTUPINFOA startup = { .cb = sizeof(startup) };
    PROCESS_INFORMATION process = {0};
    BOOL inherit = FALSE;
    DWORD flags = CREATE_NEW_CONSOLE;
    if (console == PROCESS_SHARES_CONSOLE) {
        /* As in run_process: the child writes where we write, even when redirected. */
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        inherit = TRUE;
        flags = 0;
    }

    fflush(stdout);
    if (!CreateProcessA(NULL, command, NULL, NULL, inherit, flags, NULL, NULL, &startup, &process)) {
        SET_ERROR(err, "start_process: CreateProcessA(\"%.*s\") failed, err=%lu", (int)command_line.length, command_line.data, GetLastError());
        return false;
    }
    CloseHandle(process.hThread);
    /* hProcess stays open: while it is, Windows can't give this id to another program. */
    *out = (PlatformProcess){ .id = process.dwProcessId, .native = process.hProcess };
    return true;
}

bool process_is_running(PlatformProcess *process)
{
    /* A process handle is signaled once the program has exited; 0 means don't wait for it. */
    return process->native != NULL && WaitForSingleObject(process->native, 0) == WAIT_TIMEOUT;
}

bool process_has_debugger(const PlatformProcess *process)
{
    BOOL attached = FALSE;
    return process->native != NULL && CheckRemoteDebuggerPresent(process->native, &attached) && attached;
}

void close_process(PlatformProcess *process)
{
    if (process->native != NULL) {
        CloseHandle(process->native);
    }
    *process = (PlatformProcess){0};
}
```

```c file:posix.c
// ... existing run_process ...

bool start_process(String command_line, ProcessConsole console, PlatformProcess *out, Error *err)
{
    *out = (PlatformProcess){0};
    char command[32768];
    if (!copy_native_text(command_line, CHAR_BUFFER(command), err)) {
        return false;
    }

    /* Flush first: the child gets a copy of any unwritten stdout buffer. */
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) {
        SET_ERROR(err, "start_process: fork failed: %s", strerror(errno));
        return false;
    }
    if (pid == 0) {
        if (console == PROCESS_OWN_CONSOLE) {
            /* A process group of its own: Ctrl+C in our terminal doesn't reach it. */
            setpgid(0, 0);
        }
        execl("/bin/sh", "sh", "-c", command, (char *)0);
        _exit(127);
    }
    out->id = (uint64_t)pid;
    return true;
}

bool process_is_running(PlatformProcess *process)
{
    int status = 0;
    if (process->id == 0) {
        return false;
    }
    /* 0: still running. The pid: it exited just now. -1: already collected. */
    if (waitpid((pid_t)process->id, &status, WNOHANG) == 0) {
        return true;
    }
    *process = (PlatformProcess){0};
    return false;
}

bool process_has_debugger(const PlatformProcess *process)
{
    (void)process;
    return false;
}

void close_process(PlatformProcess *process)
{
    *process = (PlatformProcess){0};
}
```

On POSIX, `id` is the shell's. Start commands that need the program's own id with `exec `, so the shell becomes the program: `exec out/engine`.

> [!success] Green
> `Process.StartProcessDoesNotWait` passes.

### 1.2 It notices an exit, and a missing program

```c file:memory_test/platform_test.c
// ... existing Process.StartProcessDoesNotWait ...

UTEST(Process, NoticesWhenAStartedProcessExits)
{
    Error err = {0};
    PlatformProcess process = {0};
    ASSERT_TRUE_MSG(start_process(S(EXIT_0), PROCESS_SHARES_CONSOLE, &process, &err), err.message);
    /* Up to 5 seconds; it takes a few milliseconds. */
    for (int tries = 0; tries < 200 && process_is_running(&process); tries += 1) {
        sleep_ms(25);
    }
    EXPECT_FALSE(process_is_running(&process));
    close_process(&process);
}

#ifdef _WIN32
UTEST(Process, StartProcessMissingProgram)
{
    Error err = {0};
    PlatformProcess process = {0};
    EXPECT_FALSE(start_process(S("no_such_program_37"), PROCESS_SHARES_CONSOLE, &process, &err));
    EXPECT_TRUE(strstr(err.message, "no_such_program_37") != NULL);
    EXPECT_TRUE(process.id == 0);
}
#endif
```

Both pass at once. Mutation check: make `process_is_running` return `process->native != NULL`. `NoticesWhenAStartedProcessExits` goes red after 5 seconds. Restore it. The missing-program test is Windows-only because on POSIX the shell starts fine and then exits with 127.

**Checkpoint.** `out\memory_test.exe --filter=Process.*` passes your Lesson 01 tests plus these three.

## 2. How to drive raddbg

[`raddbg_readme.md`](../raddbg_readme.md) in the root documents the two halves. A normal start opens the debugger window; a start with `--ipc` sends one command to a window that's already open, then exits. `attach` and `continue` are such commands. The manual doesn't say how to name a process or what comes back, so this was measured with the `raddbg.exe` in your repository (its files say 0.9.29):

| Question | Observed |
| --- | --- |
| How does `attach` take a process? | `--ipc attach <process id>`, in decimal |
| What state is the host in afterwards? | Halted. `--ipc continue` lets it run. |
| What's the exit status if no debugger is listening? | **0**, after about 10 seconds |
| Does `--ipc` right after starting raddbg work? | Yes: it waited about half a second for the new window |
| Does a DLL reload work while attached? | Yes: the host loaded the next engine and kept running |
| What happens to the host when the debugger goes away? | After `detach`: keeps running. If raddbg is **killed** while attached: the host dies with it. |

Two decisions follow:

- **Don't trust the exit status.** `devenv` asks Windows whether the host has a debugger, with [`CheckRemoteDebuggerPresent`](https://learn.microsoft.com/en-us/windows/win32/api/debugapi/nf-debugapi-checkremotedebuggerpresent). ("Remote" there means another process, not another machine.)
- **Use a private port.** By default `--ipc` drives whichever debugger is listening on the default port, perhaps one you opened for something else. `--ipc_port` isn't in the manual; it's in raddbg's [`raddbg_main.c`](https://github.com/EpicGamesExt/raddebugger/blob/master/src/raddbg/raddbg_main.c), and it works in this version on both sides. Being undocumented, it may change when you update raddbg.

### 2.1 `arena_printf`: formatted text, exactly as long as it needs

The attach command depends on the host's process id, which `devenv` learns only when it starts the host, so it can't be a string literal like every other command `devenv` runs. `arena_printf` formats into the arena: it asks [`vsnprintf`](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.19.6.12) for the length first by passing no buffer, then allocates exactly that plus the NUL, then formats. Lesson 13's `Text` does a similar job with a capacity you choose up front; this one sizes itself, and keeps `builder.c` free of the generator. That matters because `devenv.c` includes `builder.c` for its watch functions and has no use for a generator.

Declare it at the end of `builder.h`:

```c file:memory/builder.h
// ... existing declarations ...
/* printf into exactly the bytes the text needs, plus a terminator, from arena. */
bool arena_printf(Arena *arena, String *out, const char *format, ...);
```

Add `#include <stdarg.h>` at the top of `builder.c`, and a stub at its end that casts away `arena` and `format` and returns `false`. Then:

```c file:memory_test/builder_test.c
// ... existing tests ...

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

```c file:memory_test/builder_test.c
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

```c file:memory/builder.c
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

```c file:memory_test/builder_test.c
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

### 2.2 `debugger_attach_command`

Add the names to `builder.h`, after the `#endif` that closes the per-platform paths, and the declaration at the end:

```c file:memory/builder.h
#define DEBUGGER_EXE ".\\raddbg.exe"
/* Its own port, so devenv never drives a debugger you opened for something else. */
#define DEBUGGER_IPC " --ipc_port:7424"

// ... existing declarations ...
/* Tells the running debugger to attach to this process id. */
bool debugger_attach_command(Arena *arena, uint64_t process_id, String *out);
```

Stub it to `return false;` and write the test:

```c file:memory_test/builder_test.c
UTEST(Debugger, AttachCommandNamesTheProcess)
{
    Arena *arena = test_arena_reset();
    String command = {0};

    ASSERT_TRUE(debugger_attach_command(arena, 4321, &command));
    EXPECT_STREQ(".\\raddbg.exe --ipc --ipc_port:7424 attach 4321", command.data);
}
```

> [!failure] Red
> `Expected : true` / `Actual : false`.

```c file:memory/builder.c
bool debugger_attach_command(Arena *arena, uint64_t process_id, String *out)
{
    return arena_printf(arena, out, DEBUGGER_EXE " --ipc" DEBUGGER_IPC " attach %llu", (unsigned long long)process_id);
}
```

> [!success] Green
> `Debugger.AttachCommandNamesTheProcess` passes.

## 3. Improve `devenv.c`

Read the startup order first:

1. Load the compiler paths (Lesson 00).
2. Open the editor. It comes first because it's what you need when a build is red.
3. The first poll of each set builds: everything, then the engine DLL again.
4. A green build calls `ensure_host`: start the host the build just linked, open raddbg, attach, continue.
5. Watch forever.

`ensure_host` runs after **every** green build and does nothing while the host is running. So a red build at startup only delays the launch until your first good save, and a crashed host comes back with your next one. There's no separate recovery code.

The additions to Lesson 18's file are the commands at the top, `environment`, `attach_debugger`, `ensure_host` (called from `build_everything` and `build_engine`), `open_editor`, and the argument in `main`. Here is the whole file:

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
/* The editor to open on the repository; change it to yours. */
#ifdef _WIN32
#define EDITOR_COMMAND "cmd /c code ."
#define HOST_COMMAND HOST_EXE
#else
#define EDITOR_COMMAND "code ."
/* exec: the shell becomes the host, so the process id is the host's. */
#define HOST_COMMAND "exec " HOST_EXE
#endif
/* Forward slashes: raddbg reads them, and they need no escaping here. */
#define DEBUGGER_COMMAND DEBUGGER_EXE " --user:raddbg/engine.raddbg_user --project:raddbg/engine.raddbg_project" DEBUGGER_IPC

/* What this devenv has opened. */
static struct {
    bool launch; /* false for "devenv watch": open nothing */
    PlatformProcess host;
    PlatformProcess debugger;
} environment;
#define MAX_DIRECTORIES 4

/* Some directories, Lesson 04's three snapshots of them, and what a settled change runs. */
typedef struct {
    const char *directories[MAX_DIRECTORIES];
    size_t count;
    void (*on_change)(void);
    FileTimeStamp built[MAX_DIRECTORIES];
    FileTimeStamp previous[MAX_DIRECTORIES];
    FileTimeStamp current[MAX_DIRECTORIES];
} WatchSet;

static bool snapshot(WatchSet *set, Error *err)
{
    for (size_t i = 0; i < set->count; i += 1) {
        PathView path = { .data = set->directories[i], .length = strlen(set->directories[i]) };
        if (!directory_time(path, &set->current[i], err)) {
            return false;
        }
    }
    return true;
}

/* One poll of one set: the body of Lesson 04's loop. */
static bool watch_set_poll(WatchSet *set)
{
    Error err = {0};
    if (!snapshot(set, &err)) {
        printf("devenv: %s\n", err.message);
        return false;
    }
    if (should_rebuild(set->built, set->previous, set->current, set->count)) {
        size_t changed = first_changed(set->built, set->current, set->count);
        printf("\n==== %s changed ====\n", set->directories[changed]);
        memcpy(set->built, set->current, sizeof(set->built));
        set->on_change();
    }
    memcpy(set->previous, set->current, sizeof(set->previous));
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
/* Attaches the debugger to the host, opening the debugger first if needed, and lets the host run. */
static void attach_debugger(void)
{
#ifdef _WIN32
    Error err = {0};
    if (!process_is_running(&environment.debugger)) {
        close_process(&environment.debugger);
        if (!start_process(S(DEBUGGER_COMMAND), PROCESS_OWN_CONSOLE, &environment.debugger, &err)) {
            printf("devenv: no debugger: %s\n", err.message);
            return;
        }
    }

    unsigned char bytes[256];
    Arena scratch;
    arena_init(&scratch, bytes, sizeof(bytes));
    String attach = {0};
    if (!debugger_attach_command(&scratch, environment.host.id, &attach)) {
        printf("devenv: no room for the attach command\n");
        return;
    }
    step(attach);
    /* raddbg --ipc exits 0 even when nothing received the command, so ask the OS instead. */
    for (int tries = 0; tries < 40 && !process_has_debugger(&environment.host); tries += 1) {
        sleep_ms(POLL_MS);
    }
    if (!process_has_debugger(&environment.host)) {
        printf("devenv: the debugger did not attach; in raddbg use Attach (Shift+F6) and pick process %llu\n",
               (unsigned long long)environment.host.id);
        return;
    }
    /* Attaching halts the host. */
    step(S(DEBUGGER_EXE " --ipc" DEBUGGER_IPC " continue"));
    printf("devenv: raddbg attached to host %llu\n", (unsigned long long)environment.host.id);
#else
    printf("devenv: host is process %llu; attach with: lldb -p %llu\n",
           (unsigned long long)environment.host.id, (unsigned long long)environment.host.id);
#endif
}

/* Starts the host under the debugger unless it is already running. Needs a published engine. */
static void ensure_host(void)
{
    Error err = {0};
    if (!environment.launch || process_is_running(&environment.host)) {
        return;
    }
    close_process(&environment.host);
    if (!start_process(S(HOST_COMMAND), PROCESS_OWN_CONSOLE, &environment.host, &err)) {
        printf("devenv: %s\n", err.message);
        return;
    }
    printf("devenv: started host %llu\n", (unsigned long long)environment.host.id);
    attach_debugger();
}

static void build_everything(void)
{
    /* The builder first, so a new file list takes effect. */
    if (!step(S(COMPILE_BUILDER)) || !step(S(BUILDER_EXE))) {
        printf("==== FAIL: build ====\n");
        return;
    }
    if (step(S(TEST_EXE))) {
        printf("==== PASS: tests ====\n");
    } else {
        printf("==== FAIL: tests ====\n");
    }
    /* The build was green, so there is a host and an engine, whatever the tests say. */
    ensure_host();
}

/* Only the hot-reloaded DLL. devenv never loads it; a running host notices it. */
static void build_engine(void)
{
    if (!step(S(BUILDER_EXE " build_dll"))) {
        printf("==== FAIL: engine not published, a running host keeps its engine ====\n");
        return;
    }
    printf("==== PUBLISHED: a running host picks it up ====\n");
    ensure_host();
}
static WatchSet everything = { .directories = { ".", "memory", "memory_test" }, .count = 3, .on_change = build_everything };
static WatchSet engine = { .directories = { "engine" }, .count = 1, .on_change = build_engine };
static void open_editor(void)
{
    Error err = {0};
    PlatformProcess editor = {0};
    if (!start_process(S(EDITOR_COMMAND), PROCESS_OWN_CONSOLE, &editor, &err)) {
        printf("devenv: no editor: %s\n", err.message);
    }
    /* devenv never needs the editor again, and leaves it open. */
    close_process(&editor);
}

int main(int argc, char **argv)
{
    bool watch_only = argc == 2 && strcmp(argv[1], "watch") == 0;
    if (argc > 1 && !watch_only) {
        printf("usage: devenv [watch]\n");
        return 2;
    }
    Error err = {0};
    if (!create_directory(PATH_VIEW("out"), &err)) {
        printf("devenv: %s\n", err.message);
        return 1;
    }
    if (!load_env()) {
        printf("devenv: no compiler\n");
        return 1;
    }
    environment.launch = !watch_only;
    if (environment.launch) {
        /* First: the editor is what you need if the first build is red. */
        open_editor();
    }
    for (;;) {
        if (!watch_set_poll(&everything) || !watch_set_poll(&engine)) {
            return 1;
        }
        fflush(stdout);
        sleep_ms(POLL_MS);
    }
}
```

Set `EDITOR_COMMAND` to your editor. Whatever it names must be startable by `CreateProcess`, which runs `.exe` files:

| Editor | `EDITOR_COMMAND` on Windows |
| --- | --- |
| VS Code | `"cmd /c code ."` (`code` is a `.cmd` script, so `cmd` runs it) |
| Zed | `"zed ."` |
| Neovim | `"nvim ."` (it gets its own console window) |
| Sublime Text | `"\"C:\\Program Files\\Sublime Text\\subl.exe\" ."` |

What to notice:

- **Failing to open the editor or the debugger isn't fatal.** Each prints one line, and watching goes on.
- **`devenv` never builds the host separately.** Every full build links it, renaming a running one out of the way (Lesson 17 §7.3). A running host keeps the build it started from: after editing `host.c`, close the host and save, and `ensure_host` starts the new one.
- **A debugger attached to the host might hold `out\engine.pdb`, the host's own PDB, open.** If a full build then fails to link the host, `devenv` prints `FAIL: build` and doesn't run the tests; stop the debugger and save. `build_dll` isn't affected: every engine build writes a new PDB, `out\engine_build_<unixtime>.pdb` ([Lesson 17 §6](17-builder-tutorial.md#6.%20The%20engine%20build)), because raddbg does hold the engine's PDB open once the host has loaded that build. In a scratch test with raddbg 0.9.29 attached to a program called `engine.exe`, raddbg didn't hold *that program's* PDB open (it reads it once into its own `.rdi` file next to it), but it held the engine DLL's in your setup, so expect it can happen to the host's too. If it does, the same fix applies: give `host_compile_command` a stamped `/PDB:`.
- **`attach_debugger` builds its command in 256 bytes on the stack.** Every other command is a literal.
- **The debugger files are the ones in `raddbg/`**, so breakpoints live with the project. raddbg autosaves both, so expect them in `git status`.

### 3.1 `devenv watch`

Stopping `devenv` leaves the editor, the host, and the debugger open, on purpose: it's the tool you restart most often (the directories it watches are compiled into it). Started again without arguments, it would open a second set, and the second raddbg would compete for the port. So restart it with `.\devenv.exe watch`, which only watches.

The cost: in watch mode `ensure_host` does nothing, so a crashed host stays down until you start `devenv` without `watch`.

## 4. Checkpoint

`devenv.c` changed, so stop `devenv`, run the bootstrap script, and start the one program:

```text
build.bat
.\devenv.exe
```

> [!success] Green
> Expected, with your own numbers and the compiler's lines in between:
>
> ```text
> ==== . changed ====
> build: engine out\engine.dll (from out\engine_build_1733300000.dll)
> build: host out\engine.exe
> [  PASSED  ] ... tests.
> ==== PASS: tests ====
> devenv: started host 84500
> devenv: raddbg attached to host 84500
>
> ==== engine changed ====
> build: engine out\engine.dll (from out\engine_build_1733300000.dll)
> ==== PUBLISHED: a running host picks it up ====
> ```
>
> Your editor is open, a console window counts `host: frame` lines, and raddbg lists `engine.exe` as a process.
>
> The attach line may start with `donedone`, as in `donedonedevenv: raddbg attached to host 84500`. Each `raddbg --ipc` command (the attach, then the continue) prints `done` with no newline into the console it shares with `devenv`.

Then:

1. **Breakpoint.** In raddbg, open `engine/engine.c` and set a breakpoint in `engine_update`. It hits on the next frame, and the host's count stops.
2. **Predict:** with the host halted, save `engine.c` twice. What does `devenv` print, and what does the host load when you press F5? (PUBLISHED twice: building doesn't involve the host. The builder could replace `engine.dll` while the host was halted, because the host has only its own `engine_<pid>.dll` loaded. When the host runs again, its next poll sees one new time and reloads once, from the **newest** build: there's only one `engine.dll`.)
3. Remove the breakpoint and continue. `host: reloaded ...` appears and the count carries on.
4. **Recover.** Close the host's window, then save `engine.c`. `devenv` starts a new host and attaches the same raddbg. The count starts from 0: the old process took its state with it.

> [!note] What was run for this lesson
> The current listing compiles on Windows with MSVC (`/std:c11 /W4`, no warnings) and on Linux with gcc 13 (`-std=c99 -Wall -Wextra`, no warnings) in a scratch build of Lessons 00 to 19, and the two builder commands it runs were run on both: `build.exe` (fixtures, tests, engine, host; exit code 0) and `build.exe build_dll` (the engine only, picked up by a running host; see Lesson 18's note). `devenv watch` was later run with the current listing on Windows: it built everything at startup, rebuilt only the engine on each save in `engine/`, ran a full build on a save in a full-build directory, and printed the banners shown above (Lesson 18's note has the host side). The same run on Linux (WSL, gcc 13) behaved the same, including a red test run and a green one from saves in a full-build directory. Host start and raddbg attach, which `devenv watch` skips, have not been run with the current listing. The results below are from an earlier version of this file, before `build.exe` built everything and `build_dll` existed. On Windows with MSVC (`/W4`, no warnings) and your `raddbg.exe`, in a scratch tree whose engine layer is the **stub** from Lesson 18. Observed: the four unit tests; a start from a plain shell with no saved compiler paths; host started and attached on every start, and running on 3 of 3 starts where that was measured (with an earlier version of this file); a reload while attached; a killed host restarted and reattached on the next save; stopping `devenv` left host and raddbg running; `devenv watch` opened nothing. Not run: the §1.2 mutation, opening a real editor, step 1's breakpoint, step 2's halted reload, a real engine DLL, and everything on POSIX. Those runs used the old engine naming (`engine_<N>.dll` and `current.txt`). With the current scheme, a scratch `engine.exe` that loads its own `engine_<pid>.dll` copy reloaded two rebuilds of `engine.dll` while raddbg was attached through `--ipc attach` and `continue`.

**Common failures**

- **`devenv: the debugger did not attach; ...`**: raddbg was still starting, or its port is taken by one from an earlier run. Close the extra debugger, or attach by hand with Shift+F6 and the process id in the message.
- **The host window opens and its count never moves**: it's halted in the debugger. Press F5 in raddbg.
- **The host window closes at once**: run `out\engine.exe` by hand in a terminal to read its message.
- **`devenv: no compiler`**: see Lesson 00 §8's failures.
- **`devenv: no editor: ... err=2`**: the name isn't an `.exe` on `PATH`. Use a full path, or go through `cmd /c`.
- **Visual Studio opens**: you typed `devenv` without `.\` (Lesson 00 §7).

## What you proved

- `start_process` starts a program and returns; `process_is_running` notices when it ends.
- One command brings up the editor, a host, and an attached debugger, and a crashed host comes back on the next good save.
- The reload didn't change. The host still discovers its engines alone, and the tests that replicate it still describe it.

What you haven't proved: the launch code has no unit tests, only the checkpoint. On POSIX, raddbg doesn't run, so `devenv` prints an `lldb -p` command instead of attaching.

**Next:** back to the [roadmap](README.md).

## Sources and further reading

- Epic Games, [`raddbg_readme.md`](../raddbg_readme.md): "Command-Line Usage" and "Driving Another Debugger Instance".
- Epic Games, [`raddbg_main.c`](https://github.com/EpicGamesExt/raddebugger/blob/master/src/raddbg/raddbg_main.c): how `--ipc` and `--ipc_port` are read. It's the newest version, not the one in your repository.
- Microsoft, [`CreateProcessA`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessa) and [Process Creation Flags](https://learn.microsoft.com/en-us/windows/win32/procthread/process-creation-flags): `CREATE_NEW_CONSOLE`.
- Microsoft, [`CheckRemoteDebuggerPresent`](https://learn.microsoft.com/en-us/windows/win32/api/debugapi/nf-debugapi-checkremotedebuggerpresent).
- The Open Group, [`setpgid`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/setpgid.html) and [`waitpid`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/waitpid.html) with `WNOHANG`.
