# 18 · Reload pipeline: notice, snapshot, unload, copy, load, migrate in place

> [!info] What you'll accomplish
> 👀 **Notice** a new engine: `reload_poll` compares the time of `out/engine.dll` with the one it last acted on, and reloads once per build. The tests publish a fixture as their own `engine.dll` and call the same function `engine.exe` calls, so the tests replicate the host.
>
> 📸 **Snapshot** the running engine's layout and state bytes into a reload arena that is reset at the start of every reload.
>
> 🔁 **Reload under one name**: unload the host's copy, `engine_<pid>.dll`, copy the new `engine.dll` over it, and load it again.
>
> ➡️ **Migrate in place**: commit V2's size in the same reservation, let V2 initialize the same block, read V2's layout, and let the host plan and copy the fields from the snapshot.
>
> ⏸️ **Pause** on a failure after the unload: V1's bytes go back into the block, V1's layout stays, the host stops ticking, and the next good `engine.dll` continues from exactly that state.
>
> 🖥️ **Run** the loop as two programs: `devenv` builds the engine on every save, and a running `engine.exe` reloads it, keeping the engine's frame count alive across a schema change. The host never runs a compiler.

**Prerequisites.** Finish [03 · Lifetimes](03-lifetimes-tutorial.md), [04 · Test watch](04-test-watch-tutorial.md), [07 · Copy plan](07-copy-plan-tutorial.md), [09 · Live layout](09-live-layout-tutorial.md), [13 · Codegen](13-c-codegen-tutorial.md), [14 · DLL migration](14-dll-migration-tutorial.md), and [17 · Builder](17-builder-tutorial.md). `devenv` builds and passes every test, including Lesson 14's `EngineInstance.*` and `DllMigration.*` and Lesson 17's `Files.CopyFile*` and `EngineCopy.*`. The builder compiles `engine/engine.c` (`struct Game { u32 frame i32 hp }`), publishes it as `out/engine.dll` (POSIX `out/engine.so`), and makes an `out/engine.exe` that copies it to `out/engine_<pid>.dll` and ticks the copy three times. `devenv` is running in the repository root. The lessons assume a 64-bit build.

## Where this fits

Lesson 14 migrated `hp` between two **separate** blocks, from two DLLs loaded side by side from two files: each `engine_instance_open` reserved its own 32 GB, and `migrate_block` copied from one block into the other. [Lesson 17 §6](17-builder-tutorial.md#6.%20The%20engine%20build) made the builder publish every engine under one name, `out/engine.dll` (the `ENGINE_DLL` macro), and only after a successful compile, and made the host load its own copy of it, `out/engine_<pid>.dll`. This lesson joins them into the reload a running host performs, **in one block that never moves, from one file name that never changes**:

![One reload in eight steps. 1 notice that engine.dll has a new time; 2 snapshot the running layout and state into the reload arena; 3 unload engine_pid.dll; 4 copy engine.dll over engine_pid.dll; 5 load the copy and check it; 6 place V2 in the same block and read its layout; 7 the host plans and copies from the snapshot; 8 swap. A failure in steps 1 and 2 changes nothing and the old engine keeps running. A failure in steps 4 to 8 copies the snapshot bytes back, unloads V2, and pauses the host until the next engine.dll.](diagrams/18-reload-pipeline.svg)

The one file name forces the order:

1. **Notice** that `engine.dll` has a new time.
2. **Snapshot** the running engine: copy its layout and its state bytes into the reload arena.
3. **Unload** `engine_<pid>.dll`. Windows won't let anything overwrite a loaded DLL, and both loaders hand back the old image for a path that's still loaded (§5).
4. **Copy** `engine.dll` over `engine_<pid>.dll`.
5. **Load** the copy and check it: ABI, exports, a nonzero state size.
6. **Place** V2 in the same block: commit its size, let V2's `engine_init` write its defaults, and read V2's live layout.
7. **Plan and copy** from the snapshot into the block. This is the host's `migrate_block`, fed with V1's layout from the snapshot and V2's live layout. The engine initializes and uses its own state normally and never migrates anything (`AGENTS.md`).
8. **Swap**: V2's layout, module, and block become current.

**Predict:** step 6 lets V2's `engine_init` overwrite the block *before* the plan exists. Why is that safe? (Step 2 already copied every byte V1 owns into the reload arena. Step 7 copies from that copy, and every failure copies it back.)

**What a failure means now.** Lesson 14's side-by-side reload could keep V1 running when V2 failed. This one can't: from step 3 on, V1's code is unloaded, and at step 4 its file is overwritten. So a failure after step 3 **pauses** the host. The pipeline puts V1's bytes back into the block, unloads V2, and the host stops ticking. V1's layout stays in the layout arena, which only a successful swap resets. The block and that layout together describe the last good state completely, so when the next good `engine.dll` appears, the reload runs again from them, and the engine continues where it stopped. A failure in steps 1 and 2 changes nothing: the old engine keeps running.

What's real and what's faked:

- **The tests play the host.** `engine.exe` is a loop that calls `reload_poll` every few frames. The tests call `reload_poll` with the same arguments, on an `engine.dll` and a copy of their own. Whatever these tests assert is what the host does, because it's the same code.
- **Nothing in this pipeline compiles.** The host never runs a compiler or `build.exe`, so the tests don't either. A new engine reaches the host as a file with a new time. In a test, "publishing" is copying a prebuilt fixture over the test's own `engine.dll`, which is what the builder's rename does to the real one.
- **Source changes are someone else's job.** `devenv` notices a saved engine source and runs `build.exe build_dll`, with Lesson 04's `directory_time` and `should_rebuild`, which are already tested. §11 wires that. The pipeline starts later, at "`engine.dll` changed".
- **One shot before a loop.** Following the project rule in `AGENTS.md`, the whole pipeline is proven by tests that call it once (§3, §9, §10). Only then does §12 put it in the host's loop.

**How every checkpoint works.** Every function with logic in it is public and gets its own tests: write a test, add a stub so it compiles, watch an assertion fail, pass it with the simplest code, then write the next test that breaks the shortcut. When a test passes on its first run, you break the code on purpose to prove the test can fail. Work goes **outside in**: §3 writes the whole-pipeline test first and parks it; §4 to §8 build each step; §9 comes back to it. Red outputs below show clang's form; MSVC's C compiler prints only `Failure (Expected == Actual)` with the file and line ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)), and the `*_MSG` assertions print their message on both.

Every file the lesson touches:

| File | What it holds | Compiled into |
| --- | --- | --- |
| `memory/reload.h/.c` (new) | the pipeline steps, `engine_instance_reload`, `reload_poll` | the test program; `out/engine.exe` |
| `memory_test/reload_test.c` (new) | the tests | the test program |
| `memory_test/dll_test.h` (new), `dll_test.c` | Lesson 14's probe helpers, shared with `reload_test.c` | the test program |
| `memory/builder.c` | two new test sources (§2.4); two more host sources (§12) | `build.exe`, `devenv.exe` |
| `devenv.c` (repository root) | a second watch set, for `engine/` (§11) | `devenv.exe` (POSIX `devenv`), by the bootstrap script |
| `host.c` (repository root) | Lesson 17's host, its loop rewritten in §12 | `out/engine.exe` (POSIX `out/engine`), by the builder |

Nothing in the fixture DLLs changes. Every test uses Lesson 14's fixtures exactly as `build` already compiles them.

## 1. Give each allocation the lifetime of its reload

[Lesson 03](03-lifetimes-tutorial.md#1.%20Group%20allocations%20by%20when%20they%20die) sorted allocations by when they die and named a reload lifetime: "V1's layout snapshot and copied state bytes". Now that the reload exists, here is everything it allocates, and one lifetime Lesson 03's table didn't need yet:

| Lifetime | Dies when | What lives there | Where |
| --- | --- | --- | --- |
| Process | `engine.exe` exits | the 32 GB engine reservation and the block in it | `EngineInstance.pages` (Lesson 14) |
| Module | the next successful swap | the current module's layout, `current.layout` | a **layout arena**, reset when V2 becomes current |
| Reload | the next reload starts | V1's layout copy, V1's state bytes copy, V2's layout | a **reload arena**, reset at the start of every reload |

Why each item is a reload-lifetime item, and why none may outlive it:

- **V1's layout copy.** `current.layout` is already a deep copy that outlives V1's DLL (Lesson 14 §4.5), so unloading V1 in step 3 doesn't touch it. But the swap resets the layout arena, which is where `current.layout` lives, and the planner still needs V1's description after that. So the reload copies it first. Nothing reads it after the reload ends.
- **V1's state bytes copy.** V2's `engine_init` rewrites the block in place. Until the reload has succeeded or paused, this copy is the only record of V1's state; afterwards it's either migrated or copied back, and dead either way.
- **V2's layout.** `capture_layout` needs an arena while V2 is still on trial. If V2 becomes current, the swap copies its layout into the layout arena, because the **next** reload resets this one and then reads `current.layout`: a `current.layout` left in the reload arena would be the exact bug from [Lesson 03 §3.3](03-lifetimes-tutorial.md#3.3%20The%20classic%20bug%3A%20a%20pointer%20that%20outlives%20its%20frame), a pointer kept across a reset.
- **The copy plan.** It never reaches the reload arena: `migrate_block` (Lesson 14) builds it in a 64-operation array on its own stack and throws it away when it returns. When you remove that shortcut, size the array from the two layouts and carve it from the reload arena; the lifetime is the same.

**A paused host allocates nothing.** Its last good layout is still `current.layout` in the layout arena, because no swap reset it, and its last good bytes are back in the block. The next reload snapshots both, exactly as it would for a running engine.

Resetting at the **start** of a reload rather than the end keeps the last reload's scratch inspectable in a debugger until the next save, and it means a reload that returned early can never leave the arena dirty for the next one.

## 2. Create the files

### 2.1 Share Lesson 14's probe helpers

`reload_test.c` needs `HoldImage`, `ImageWasReleased`, `ReadValues`, and `FIXTURE`, which are `static` in `dll_test.c`. Move their declarations into a header both test files include. Create `memory_test/dll_test.h`:

```c file:memory_test/dll_test.h
#ifndef DLL_TEST_H
#define DLL_TEST_H

#include "engine_host.h"

/* build writes every fixture here, and runs the tests from the repository root. */
#ifdef _WIN32
#define FIXTURE(name) "out\\fixtures\\" name ".dll"
#else
#define FIXTURE(name) "out/fixtures/" name ".so"
#endif

/* Takes the test's own reference to path's image and touches it once. */
bool HoldImage(const char *path, PlatformLibrary *probe);
/* Drops the probe and loads path again. A fresh image (first touch) means no one else still held it. */
bool ImageWasReleased(PlatformLibrary *probe, const char *path);
/* Calls the fixture's own read export: the engine's normal access path, not a host cast. */
bool ReadValues(EngineInstance *instance, int32_t *hp, int32_t *ammo);

#endif
```

Then open `memory_test/dll_test.c`:

1. Replace `#include "engine_host.h"` with `#include "dll_test.h"`.
2. Delete the `#ifdef _WIN32` block that defines `FIXTURE`; it lives in the header now.
3. Remove `static` from the definitions of `HoldImage`, `ImageWasReleased`, and `ReadValues`. Keep their bodies, `TouchFn`, and `ReadFn` as they are.

```c file:memory_test/dll_test.c
#include "utest.h"
#include "dll_test.h"
#include "test_arena.h"
#include <stdint.h>
#include <string.h>

typedef uint32_t (ENGINE_CALL *TouchFn)(void);

bool HoldImage(const char *path, PlatformLibrary *probe)
{
    // ... existing body ...
}

bool ImageWasReleased(PlatformLibrary *probe, const char *path)
{
    // ... existing body ...
}

// ... existing ReadFn typedef ...

bool ReadValues(EngineInstance *instance, int32_t *hp, int32_t *ammo)
{
    // ... existing body ...
}

// ... existing Library, EngineModule, DllSnapshot, EngineInstance, and DllMigration tests ...
// ... existing EngineCopy tests from Lesson 17 ...
```

They stay helpers that return `bool`: utest's assertions only work inside a test body.

### 2.2 Declare the whole API

Create `memory/reload.h`. Every function the lesson builds is declared now, so the header is written once; each section below explains its function before testing it.

```c file:memory/reload.h
#ifndef RELOAD_H
#define RELOAD_H

#include "engine_host.h"

/* What one poll of engine.dll did. */
typedef enum {
    RELOAD_NOTHING_NEW, /* engine.dll has the time this host last acted on */
    RELOAD_SWAPPED,     /* a new engine.dll was copied, loaded, migrated into, and is now current */
    RELOAD_REFUSED,     /* a new engine.dll was refused; err says why; current->module.is_open says
                           whether the old engine still runs or the host is paused */
    RELOAD_UNREADABLE   /* engine.dll's time could not be read; nothing changed; err says why */
} ReloadResult;

/* What the host remembers between polls. */
typedef struct {
    FileTimeStamp seen; /* engine.dll's time when this host last acted on it: loaded or refused */
} ReloadWatch;

typedef struct {
    EngineLayout layout;   /* V1's layout, packed into the reload arena */
    MemoryBlock state;     /* a copy of V1's state bytes, in the reload arena */
} ReloadSnapshot;

/* Copies current's layout and state bytes into a fresh reload arena. Needs no module. */
bool reload_snapshot(const EngineInstance *current, Arena *reload_arena, ReloadSnapshot *out, Error *err);
/* Opens a candidate and checks what needs no block: ABI, exports, a nonzero state size.
   On failure the candidate is unloaded again. */
bool reload_open(const char *path, EngineModule *out, uint64_t *state_size, Error *err);
/* Commits state_size bytes in the reservation, lets the candidate's init rewrite the block in place,
   and captures its live layout into the reload arena. Never releases pages or unloads. */
bool reload_place(EngineInstance *next, uint64_t state_size, PlatformPages *pages,
                  Arena *reload_arena, Error *err);
/* Makes next current, keeping current's pages. The pipeline has already closed current's module.
   On failure nothing has changed. */
bool reload_swap(EngineInstance *current, EngineInstance *next, Arena *layout_arena, Error *err);
/* Snapshot, unload, copy source over copy_path, open, place, migrate, swap. On a failure before
   the unload, current still runs. After it, current is paused: no module, V1's bytes back in the
   block, V1's layout kept, ready for the next attempt. */
bool engine_instance_reload(EngineInstance *current, PathView source, const char *copy_path,
                            Arena *layout_arena, Arena *reload_arena, Error *err);

/* Records source's time. Call it before the first copy, so only a later build is news. */
bool reload_watch_init(ReloadWatch *watch, PathView source, Error *err);
/* Reloads from source when its time differs from the one this host last acted on. */
ReloadResult reload_poll(EngineInstance *current, ReloadWatch *watch, PathView source,
                         const char *copy_path, Arena *layout_arena, Arena *reload_arena, Error *err);

#endif
```

Some choices worth a sentence each:

- **There is no build step in this header.** The first version of this pipeline took a "build" function pointer and ran it before reloading. That put a compiler inside the host. Now the only thing that crosses from the build side to the runtime side is one file, and `reload_poll` is the function that looks at it.
- **Two paths, two types.** `source` is `engine.dll`, which the host only reads and copies, so it's a `String` like every other path given to the platform layer. `copy_path` goes to `load_library`, which needs a terminated `char` array, as `engine_instance_open` already does.
- **`reload_poll` returns an enum, not a `bool`.** A poll has four outcomes and the host treats each differently: most polls find nothing new and print nothing; a swap and a refusal each print one line; an unreadable `engine.dll` prints once and waits.
- **`ReloadWatch` is the host's memory between polls.** `seen` is why a build is acted on once, even when the reload was refused. §10 tests it.
- **The files are parameters.** `reload.c` never names `out/engine.dll`. The host passes `PATH_VIEW(ENGINE_DLL)` and its own copy; the tests pass files of their own, so a test can never disturb a host you left running.
- **"Paused" isn't a new state variable.** It's `current->module.is_open == false` while `current.block` and `current.layout` still describe the last good state. Lesson 14's `engine_module_close` already returns `true` for a module that isn't open, so the pipeline needs no special case for a second attempt.
- **V2 is an `EngineInstance` too.** `reload_open` fills `next.module`; `reload_place` fills `next.block` and `next.layout`. Its `pages` stay zero: V2 borrows the reservation and never owns it, so nothing about V2 can ever release it.
- **`reload_place` takes `PlatformPages *`, not an instance.** It commits through that pointer, so `current.pages.committed` grows in place. A copy of the struct would commit the OS pages and leave the host's bookkeeping behind.

Create `memory/reload.c` with `#include "reload.h"` and `#include <string.h>`, and a stub for each of the eight functions that casts every parameter to `void`, as earlier lessons did. The six `bool` functions return `false`, and `reload_poll` returns `RELOAD_NOTHING_NEW`. For example:

```c file:memory/reload.c
#include "reload.h"
#include <string.h>

bool reload_snapshot(const EngineInstance *current, Arena *reload_arena, ReloadSnapshot *out, Error *err)
{
    (void)current;
    (void)reload_arena;
    (void)out;
    (void)err;
    return false;
}

// ... the same kind of stub for the other seven ...
```

### 2.3 Start the test file

Create `memory_test/reload_test.c` with five helpers:

```c file:memory_test/reload_test.c
#include "utest.h"
#include "reload.h"
#include "dll_test.h"
#include "test_arena.h"
#include <stdint.h>
#include <string.h>

/* The tests' own engine.dll and engine_<pid>.dll, in place of the builder's and the host's. */
#ifdef _WIN32
#define TEST_SOURCE "out\\reload_test\\engine.dll"
#define TEST_COPY "out\\reload_test\\engine_copy.dll"
#else
#define TEST_SOURCE "out/reload_test/engine.so"
#define TEST_COPY "out/reload_test/engine_copy.so"
#endif

/* Plays the builder's last step: a new engine.dll appears where the host looks for it. */
static bool Publish(const char *fixture, Error *err)
{
    /* Lesson 01 §4.8: a new file time needs more than one tick of the file system's clock. */
    sleep_ms(50);
    return create_directory(PATH_VIEW("out/reload_test"), err)
        && copy_file(path_cstr(fixture), PATH_VIEW(TEST_SOURCE), err);
}

/* Plays engine.exe's startup (Lesson 17 §7.2): note engine.dll's time, copy it, open the copy. */
static bool StartHost(Arena *layouts, EngineInstance *current, ReloadWatch *watch, Error *err)
{
    return reload_watch_init(watch, PATH_VIEW(TEST_SOURCE), err)
        && copy_file(PATH_VIEW(TEST_SOURCE), PATH_VIEW(TEST_COPY), err)
        && engine_instance_open(TEST_COPY, layouts, current, err);
}

/* One arena per lifetime: the current module's layout, and one reload's scratch. */
static bool SplitArenas(Arena *arena, Arena *layouts, Arena *reload)
{
    return arena_split(arena, 64u << 10, 16, layouts) && arena_split(arena, 64u << 10, 16, reload);
}

/* What an arena looks like to a stale pointer after its owner reset and reused it. */
static void Poison(Arena *arena)
{
    memset(arena->base, 0xCD, arena->used);
    arena_reset(arena);
}
```

- `Publish` does to `TEST_SOURCE` what the builder's rename does to `out/engine.dll`: a complete new file appears under the watched name. It never runs a compiler, so a test reloads in milliseconds instead of seconds. The 50 ms pause is Lesson 01's: `copy_file` on POSIX writes a new file, and two copies within one clock tick would get the same time. On Windows, `CopyFileA` keeps the fixture's own time, the time it was linked, and every fixture was linked at a different moment.
- `StartHost` is the first half of `host.c`, in the same order. The time is read **before** the copy: a build that lands between the two gets reloaded once more for nothing, but is never missed.
- `TEST_SOURCE` and `TEST_COPY` are under `out/reload_test/`, not `out/`. The real `engine.dll` belongs to the builder, and a host may be running. They use backslashes on Windows because `TEST_COPY` goes to `load_library`, like `FIXTURE`.
- `SplitArenas` gives each test the two arenas from §1, carved from the shared test arena with Lesson 03's `arena_split`. 64 KB each is far more than these fixtures use. The 16-byte alignment is more than `snapshot_layout`'s `REGION_ALIGN` check needs (Lesson 14 §3.4).
- `Poison` is [Lesson 03 §4](03-lifetimes-tutorial.md#4.%20The%20shared%20test%20arena)'s `0xCD` trick, applied to one arena: anything that still points into it afterwards reads `0xCD` bytes. Tests use it to prove a copy doesn't depend on the arena it came from.

`path_cstr` is the helper Lesson 14 added to `platform.h` for its fixture loop: a terminated C string as a `PathView`.

### 2.4 Add the files to the build

In `memory/builder.c`, add the test and the library to `TEST_SOURCES` right after `engine_host.c`:

```c file:memory/builder.c
#define TEST_SOURCES                \
    // ... existing entries through dll_test.c ...
    LIBRARY "engine_host.c",        \
    TESTS "reload_test.c",          \
    LIBRARY "reload.c",             \
    // ... PLATFORM_SOURCE, still last ...
```

**Checkpoint.** Save. `devenv` recompiles the builder first, so the new list is in effect. Every earlier test still passes, and the new file has no tests yet. If you see `undefined symbol: _HoldImage` (clang) or `LNK2019: unresolved external symbol HoldImage` (MSVC), one of the three helpers in `dll_test.c` still says `static`. MSVC may warn that `StartHost` and `Publish` are unreferenced until §3 uses them.

## 3. Start outside: the whole reload in one test

Write the test that describes the goal, as the host would live it. V1 runs, `hp` is `37`. `engine_v2` is published. The host polls, and after the reload V2's own code reads `hp = 37` and `ammo = 12` from the **same** block address, loaded from the **same** file name.

```c file:memory_test/reload_test.c
// ... helpers ...

UTEST(Reload, MigratesHpIntoV2InPlace)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    Error err = {0};
    EngineInstance current = {0};
    ReloadWatch watch = {0};
    /* What engine.exe does at startup, on the engine the builder published last. */
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_v1"), &err), err.message);
    ASSERT_TRUE_MSG(StartHost(&layouts, &current, &watch, &err), err.message);
    unsigned char *const base = current.block.base;

    /* What the builder does last: a new engine.dll appears. */
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_v2"), &err), err.message);
    /* What engine.exe does every few frames. */
    ReloadResult result = reload_poll(&current, &watch, PATH_VIEW(TEST_SOURCE), TEST_COPY, &layouts, &reload, &err);
    ASSERT_TRUE_MSG(result == RELOAD_SWAPPED, err.message);

    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_EQ(12, ammo);
    /* In place: the block never moved. */
    EXPECT_TRUE(current.block.base == base);
    /* Under the same name: the host loaded its own copy again. */
    EXPECT_STREQ(TEST_COPY, current.module.library.name);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

`engine_instance_open` (inside `StartHost`) is Lesson 14's, unchanged: it reserves 32 GB, commits V1's 16 bytes, runs V1's `engine_init`, and captures V1's layout into `layouts`, the arena whose lifetime is "until the next swap".

Read the middle statements as three programs. `Publish` is the builder finishing. `reload_poll` is one turn of the host's loop. There is no `devenv` in the test, and no compiler: by the time anything reaches the host, the DLL is a file on disk. The result is compared with `==` inside `ASSERT_TRUE_MSG` because MSVC's C mode prints no values for `ASSERT_EQ` anyway (Lesson 00 §2), and this reads as the sentence it is.

Run `out/memory_test '--filter=Reload.*'` (Windows: `out\memory_test.exe --filter=Reload.*`).

> [!failure] Red
> The first assertion that fails is `StartHost`'s, because `reload_watch_init` is a stub:
>
> ```text
> memory_test/reload_test.c:58: Failure
>   Expected : true
>     Actual : false
> [  FAILED  ] Reload.MigratesHpIntoV2InPlace
> ```
>
> Your line number depends on your helpers. There's no `Message :` line: the assertion passes `err.message`, which is empty because nothing failed inside the pipeline (nothing ran), and utest prints that line only for a non-empty message.

**Park it and go one level in.** Passing this honestly needs steps that don't exist. Make the test's first statement a skip:

```c file:memory_test/reload_test.c
UTEST(Reload, MigratesHpIntoV2InPlace)
{
    UTEST_SKIP("parked until 9: the reload needs its steps");
    // ... keep the rest of the test ...
}
```

Every run now lists it under `[  SKIPPED ]`, so the goal stays visible without failing the build ([Lesson 13](13-c-codegen-tutorial.md) parks tests the same way). MSVC also warns `C4702: unreachable code` for the lines after the skip; that warning goes away with the skip in §9.

## 4. Snapshot V1: `reload_snapshot`

### 4.1 Copy the layout

```c file:memory_test/reload_test.c
// ... Reload.MigratesHpIntoV2InPlace ...

UTEST(ReloadSnapshot, CopiesTheLayout)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);

    ReloadSnapshot snapshot = {0};
    ASSERT_TRUE_MSG(reload_snapshot(&current, &reload, &snapshot, &err), err.message);
    /* The swap resets the layout arena; the snapshot must not point into it. */
    Poison(&layouts);

    ASSERT_EQ((uint32_t)1, snapshot.layout.region_count);
    EXPECT_STREQ("Player", snapshot.layout.regions[0].name);
    EXPECT_EQ((uint64_t)12, snapshot.layout.regions[0].offset);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

`Poison(&layouts)` does to V1's layout what a successful swap will do: reset its arena. Only a deep copy survives that. `12` is V1's live `Player` offset from Lesson 14 §5.3: an 8-byte index plus one 4-byte engine word.

> [!failure] Red
> `out/memory_test '--filter=ReloadSnapshot.*'`: the stub returns `false` at the `ASSERT_TRUE_MSG` on `reload_snapshot` (`Expected : true`, `Actual : false`).

> [!success] Green
> Lesson 14 already wrote the deep copy. Call it:

```c file:memory/reload.c
bool reload_snapshot(const EngineInstance *current, Arena *reload_arena, ReloadSnapshot *out, Error *err)
{
    /* First: snapshot_layout only packs into a fresh arena. */
    return snapshot_layout(&current->layout, reload_arena, &out->layout, err);
}
```

`snapshot_layout` refuses an arena whose `used` isn't `0` (Lesson 14 §3.4), so the layout has to be the **first** thing in the reload arena. That's why the comment says "first", and why §9.2 will need the reset.

### 4.2 Copy the state bytes

```c file:memory_test/reload_test.c
// ... ReloadSnapshot.CopiesTheLayout ...

UTEST(ReloadSnapshot, CopiesTheStateBytes)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);

    ReloadSnapshot snapshot = {0};
    ASSERT_TRUE_MSG(reload_snapshot(&current, &reload, &snapshot, &err), err.message);
    /* What V2's init will do to the block. */
    memset(current.block.base, 0, current.block.capacity);

    /* Checked first: reading snapshot.state.base before it's set would read address 12. */
    ASSERT_EQ(current.block.capacity, snapshot.state.capacity);
    const RegionLayout *player = &snapshot.layout.regions[0];
    const size_t hp_at = (size_t)(player->offset + player->fields[0].offset);
    int32_t hp = 0;
    memcpy(&hp, snapshot.state.base + hp_at, sizeof(hp));
    EXPECT_EQ(37, hp);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

The test finds `hp` the way the migrator will: the region's live offset plus the field's offset, both from the layout. It never casts to V1's struct. `memset` plays V2's `engine_init`, which zeroes the whole block before writing its own values (Lesson 14 §5.1).

> [!failure] Red
> The `ASSERT_EQ` stops the test before anything reads through a `NULL` base:
>
> ```text
>   Expected : (current.block.capacity) == (snapshot.state.capacity)
>     Actual : 16 vs 0
> ```

> [!success] Green
> Carve V1's byte count from the reload arena, after the layout, and copy:

```c file:memory/reload.c
bool reload_snapshot(const EngineInstance *current, Arena *reload_arena, ReloadSnapshot *out, Error *err)
{
    /* First: snapshot_layout only packs into a fresh arena. */
    if (!snapshot_layout(&current->layout, reload_arena, &out->layout, err)) {
        return false;
    }
    unsigned char *bytes = arena_alloc(reload_arena, current->block.capacity, 16);
    /* Checked before its test: memcpy into NULL would crash, not fail an assertion. */
    if (bytes == NULL) {
        return layout_error(err, "reload arena too small for the state");
    }
    memcpy(bytes, current->block.base, current->block.capacity);
    out->state = (MemoryBlock){ .base = bytes, .capacity = current->block.capacity };
    return true;
}
```

`current->block.capacity` is the state size V1 reported (16), not the committed size (a whole page): only those bytes are V1's state. Alignment `16` matches what `malloc` would guarantee on these platforms; the copy is only read with `memcpy`, so it needs none, but an aligned copy keeps a debugger's view of it readable. `layout_error` is Lesson 14's one-line "write the message, return `false`".

### 4.3 Refuse a reload arena too small for the state

The `NULL` check came before its test because its red would be undefined behavior. Pin it now:

```c file:memory_test/reload_test.c
// ... ReloadSnapshot.CopiesTheStateBytes ...

UTEST(ReloadSnapshot, RefusesAReloadArenaTooSmallForTheState)
{
    Arena *arena = test_arena_reset();
    Arena layouts;
    ASSERT_TRUE(arena_split(arena, 64u << 10, 16, &layouts));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    /* Room for the layout's copy, and not one byte for the state. */
    Arena reload;
    ASSERT_TRUE(arena_split(arena, snapshot_size(&current.layout), 16, &reload));

    ReloadSnapshot snapshot = {0};
    EXPECT_FALSE(reload_snapshot(&current, &reload, &snapshot, &err));
    EXPECT_STREQ("reload arena too small for the state", err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

`snapshot_size` (Lesson 14 §3.3) is exactly what `snapshot_layout` will use, so the layout fits and the state doesn't. It passes. Mutation check: replace `return layout_error(err, "reload arena too small for the state");` with `return false;`. The message comes back empty (`Expected : "reload arena too small for the state"`, `Actual : ""`). Restore it.


### 4.4 Snapshot a paused engine

The second attempt after a refused build snapshots an engine whose module is gone. Pin that the snapshot doesn't need one:

```c file:memory_test/reload_test.c
// ... ReloadSnapshot.RefusesAReloadArenaTooSmallForTheState ...

UTEST(ReloadSnapshot, NeedsNoModule)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    /* A paused host: the module is gone, the layout and the block are not. */
    ASSERT_TRUE_MSG(engine_module_close(&current.module, &err), err.message);

    ReloadSnapshot snapshot = {0};
    ASSERT_TRUE_MSG(reload_snapshot(&current, &reload, &snapshot, &err), err.message);

    ASSERT_EQ((uint32_t)1, snapshot.layout.region_count);
    EXPECT_STREQ("Player", snapshot.layout.regions[0].name);
    EXPECT_EQ(current.block.capacity, snapshot.state.capacity);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

It passes: `reload_snapshot` reads `current->layout` and `current->block` and nothing else, and Lesson 14 §4.5 proved a captured layout outlives its DLL. The test is here for the day someone adds "is the module open?" to the snapshot. Try it: add `if (!current->module.is_open) { return layout_error(err, "no module"); }` at the top of `reload_snapshot`. This test goes red with `Message : no module`. Remove it.

**Checkpoint.** `'--filter=ReloadSnapshot.*'` reports `[  PASSED  ] 4 tests.`

## 5. Load the copy: `reload_open`

In the host this runs on `engine_<pid>.dll`, right after step 4 wrote it, with V1 already unloaded. Nothing in this step writes the block, so a refusal here leaves V1's bytes exactly as they were. Opening checks everything that needs no block: Lesson 14's ABI and layout exports through `engine_module_open`, then the two state exports, then a nonzero state size.

**Why V1 has to be unloaded first.** The copy's path is the same on every reload, and both loaders recognize a path that's already loaded and return that image instead of reading the file again. [`LoadLibraryA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibrarya): "If the specified module is already loaded in the process, the function returns a handle to the module." On Linux, measured in WSL: with one handle to `engine_<pid>.so` still open, a new file renamed over that path, and `dlopen` called again, the program got the **old** image back. On Windows it wouldn't get that far: `CopyFileA` over a loaded DLL fails with `err=32`. So V2 must never be loaded while anything still holds V1 under that name, and everything the reload needs from V1 is copied out (step 2) before V1 goes.

The unit tests below open fixtures by their own paths. `reload_open` doesn't care where a file came from, so they don't need a copy.

### 5.1 Open a candidate and report its state size

```c file:memory_test/reload_test.c
// ... ReloadSnapshot tests ...

UTEST(ReloadOpen, OpensACandidate)
{
    EngineModule v2 = {0};
    uint64_t state_size = 0;
    Error err = {0};

    ASSERT_TRUE_MSG(reload_open(FIXTURE("engine_v2"), &v2, &state_size, &err), err.message);
    /* 64-bit V2: an 8-byte index, two engine words, ammo, hp. */
    EXPECT_EQ((uint64_t)24, state_size);
    EXPECT_TRUE_MSG(engine_module_close(&v2, &err), err.message);
}
```

> [!failure] Red
> `ASSERT_TRUE_MSG` fails with `Expected : true`, `Actual : false`, and no `Message :` line: the stub returns `false` without setting `err`, and utest skips the line for an empty message.

> [!success] Green
> Open the module with Lesson 14's `engine_module_open`, which already checks the ABI and the layout exports and unloads a file it refuses. Then resolve the two state exports the way `engine_instance_open` does, and report the size. Replace the stub in `reload.c`:

```c file:memory/reload.c
bool reload_open(const char *path, EngineModule *out, uint64_t *state_size, Error *err)
{
    if (!engine_module_open(path, out, err)) {
        return false;
    }
    StateSizeFn size = (StateSizeFn)library_symbol(&out->library, "engine_state_size");
    InitFn init = (InitFn)library_symbol(&out->library, "engine_init");
    /* Checked before its test: reload_place calls init, and calling a NULL export would crash. */
    if (size == NULL || init == NULL) {
        return close_after_failure(out, err, "missing state export");
    }
    *state_size = size();
    return true;
}
```

`init` is resolved only to check that it exists. `reload_place` looks it up again when it calls it, so `EngineModule` doesn't change.

### 5.2 Refuse a module without state

```c file:memory_test/reload_test.c
// ... ReloadOpen.OpensACandidate ...

UTEST(ReloadOpen, RefusesAModuleWithoutState)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("snapshot_v1"), &probe));
    EngineModule v2 = {0};
    uint64_t state_size = 0;
    Error err = {0};
    EXPECT_FALSE(reload_open(FIXTURE("snapshot_v1"), &v2, &state_size, &err));
    EXPECT_STREQ("missing state export", err.message);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("snapshot_v1")));
}
```

`snapshot_v1` has the layout ABI but no state exports. It passes: it pins the early check. Mutation check: replace `close_after_failure(out, err, "missing state export")` with `layout_error(err, "missing state export")`, which reports without unloading. `ImageWasReleased` fails: a refused candidate stayed mapped. Restore it.

### 5.3 Refuse a zero state size

```c file:memory_test/reload_test.c
// ... ReloadOpen.RefusesAModuleWithoutState ...

UTEST(ReloadOpen, RefusesAZeroStateSize)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("zero_state"), &probe));
    EngineModule v2 = {0};
    uint64_t state_size = 0;
    Error err = {0};
    EXPECT_FALSE(reload_open(FIXTURE("zero_state"), &v2, &state_size, &err));
    EXPECT_STREQ("invalid state size", err.message);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("zero_state")));
}
```

> [!failure] Red
> All three checks fail: the open succeeds (`Expected : false`, `Actual : true`), the message is empty, and the image stays loaded.

> [!success] Green
> Same rule as Lesson 14 §5.2: zero is not a state size. Replace the last two lines of `reload_open`:

```c file:memory/reload.c
    *state_size = size();
    /* Zero bytes is no state at all, and committing zero bytes succeeds with nothing usable. */
    if (*state_size == 0) {
        return close_after_failure(out, err, "invalid state size");
    }
    return true;
```

### 5.4 Refuse an incompatible ABI

```c file:memory_test/reload_test.c
// ... ReloadOpen.RefusesAZeroStateSize ...

UTEST(ReloadOpen, RefusesAWrongAbi)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("wrong_abi"), &probe));
    EngineModule v2 = {0};
    uint64_t state_size = 0;
    Error err = {0};
    EXPECT_FALSE(reload_open(FIXTURE("wrong_abi"), &v2, &state_size, &err));
    EXPECT_STREQ("missing or incompatible engine ABI", err.message);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("wrong_abi")));
}
```

It passes: `engine_module_open` already refuses version `1` and unloads it (Lesson 14 §4.4). The test is here because "a candidate built against another ABI never gets near the block" is a rule of the reload, not just of opening. Mutation check: change the `return false;` under `engine_module_open` in `reload_open` to `return true;`. `EXPECT_FALSE` fails. Restore it.

**Checkpoint.** `'--filter=ReloadOpen.*'` reports `[  PASSED  ] 4 tests.`


## 6. Place V2 in V1's block: `reload_place`

Now V2 touches the block. Three things happen, in this order:

1. **Commit V2's size in V1's reservation.** `commit_pages` on a range that's partly committed keeps the bytes already there and never moves `base` (Lesson 01). Windows documents the part that matters: "An attempt to commit a page that is already committed does not cause the function to fail" ([`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc)). A bigger V2 commits a longer prefix; V2's 24 bytes fit in the page V1 already committed, so here nothing changes at all.
2. **Let V2's `engine_init` rewrite the block.** V2 initializes its own state normally, as if it were starting fresh. It knows nothing about V1 and doesn't implement any migration (`AGENTS.md`).
3. **Capture V2's live layout** into the reload arena. This has to come after `init`: V2 describes where its regions are by reading the index its `init` just wrote ([Lesson 09](09-live-layout-tutorial.md), Lesson 14 §5.3). Before `init` there's nothing to describe.

That third point is why the plan can't come first. The planner needs V2's live offsets, and they only exist after V2 has written the block. The snapshot from §4 is what makes writing first safe.

In the host, V1's module is already unloaded when this runs (step 3). These tests leave it loaded, because `reload_place` never looks at the current module, only at the pages it's given, and that keeps each test short.

### 6.1 Initialize V2 in the same block

```c file:memory_test/reload_test.c
// ... ReloadOpen tests ...

UTEST(ReloadPlace, InitializesV2InTheSameBlock)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    unsigned char *const base = current.block.base;
    EngineInstance next = {0};
    uint64_t state_size = 0;
    ASSERT_TRUE_MSG(reload_open(FIXTURE("engine_v2"), &next.module, &state_size, &err), err.message);

    ASSERT_TRUE_MSG(reload_place(&next, state_size, &current.pages, &reload, &err), err.message);

    EXPECT_TRUE(next.block.base == base);
    EXPECT_TRUE(current.pages.base == base);
    EXPECT_GE(current.pages.committed, (size_t)24);
    /* V2's init wrote its own values: nothing has migrated yet. */
    int32_t hp = -1;
    int32_t ammo = -1;
    EXPECT_TRUE(ReadValues(&next, &hp, &ammo));
    EXPECT_EQ(0, hp);
    EXPECT_EQ(12, ammo);
    ASSERT_EQ((uint32_t)1, next.layout.region_count);
    EXPECT_EQ((uint64_t)16, next.layout.regions[0].offset);
    EXPECT_TRUE_MSG(engine_module_close(&next.module, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

The test closes `next.module` with `engine_module_close`, **never** `engine_instance_close`: `next` doesn't own the pages, and closing it as an instance would release V1's reservation. `hp` reads `0` because V2's `init` zeroed the block; `16` is V2's `Player` offset (8-byte index, two engine words).

> [!failure] Red
> `out/memory_test '--filter=ReloadPlace.*'`: the stub fails the `ASSERT_TRUE_MSG` on `reload_place`.

> [!success] Green
> Commit, point the block at the same base, run `init`, capture. Ignore `init`'s result for now; §6.2 makes it count.

```c file:memory/reload.c
bool reload_place(EngineInstance *next, uint64_t state_size, PlatformPages *pages,
                  Arena *reload_arena, Error *err)
{
    InitFn init = (InitFn)library_symbol(&next->module.library, "engine_init");
    /* reload_open refused a module without it; checked again because calling NULL would crash. */
    if (init == NULL) {
        return layout_error(err, "missing state export");
    }
    /* Checked before its test: init would write into pages that aren't committed. */
    if (!commit_pages(pages, (size_t)state_size, err)) {
        return false;
    }
    /* The same base as V1's block: commit_pages kept its bytes and never moves the reservation. */
    next->block = (MemoryBlock){ .base = pages->base, .capacity = (size_t)state_size };
    init(next->block.base, state_size, err);
    return capture_layout(next->module.layout_size, next->module.layout,
                          next->block.base, state_size, reload_arena, &next->layout, err);
}
```

`capture_layout` (Lesson 14 §3.5) splits a fresh child from the reload arena after V1's snapshot, so V2's layout lands next to V1's copies and dies with them. The `init == NULL` check has no test: through the pipeline, `reload_open` has already refused such a module. It stays so a direct caller gets a message instead of a jump to address zero.

### 6.2 Report a failed init

```c file:memory_test/reload_test.c
// ... ReloadPlace.InitializesV2InTheSameBlock ...

UTEST(ReloadPlace, ReportsAFailedInit)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    EngineInstance next = {0};
    uint64_t state_size = 0;
    ASSERT_TRUE_MSG(reload_open(FIXTURE("init_fails"), &next.module, &state_size, &err), err.message);

    EXPECT_FALSE(reload_place(&next, state_size, &current.pages, &reload, &err));
    EXPECT_STREQ("fixture init failed", err.message);
    EXPECT_TRUE_MSG(engine_module_close(&next.module, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

`init_fails` (Lesson 14 §5.2) reports a 4-byte state and an `init` that always fails.

> [!failure] Red
> It does return `false`, but for the wrong reason. The capture ran anyway and failed on the fixture, which only has a fixed layout:
>
> ```text
>   Expected : "fixture init failed"
>     Actual : "this fixture only describes a fixed layout"
> ```
>
> The first error was overwritten by a second one that only happened because the first was ignored.

> [!success] Green
> Stop at `init`'s failure:

```c file:memory/reload.c
    next->block = (MemoryBlock){ .base = pages->base, .capacity = (size_t)state_size };
    if (!init(next->block.base, state_size, err)) {
        return false;
    }
    return capture_layout(next->module.layout_size, next->module.layout,
                          next->block.base, state_size, reload_arena, &next->layout, err);
```

`reload_place` doesn't unload V2 or restore anything when it fails. Undoing is the pipeline's job (§9), because only the pipeline holds the snapshot.

### 6.3 Refuse a state larger than the reservation

```c file:memory_test/reload_test.c
// ... ReloadPlace.ReportsAFailedInit ...

UTEST(ReloadPlace, RefusesAStateLargerThanTheReservation)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    EngineInstance next = {0};
    uint64_t state_size = 0;
    ASSERT_TRUE_MSG(reload_open(FIXTURE("huge_state"), &next.module, &state_size, &err), err.message);

    EXPECT_FALSE(reload_place(&next, state_size, &current.pages, &reload, &err));
    EXPECT_TRUE_MSG(strstr(err.message, "commit_pages") != NULL, err.message);
    EXPECT_TRUE_MSG(engine_module_close(&next.module, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

`huge_state` asks for one byte more than 32 GB. This is the one realistic way a reload runs out of room, because the reservation is fixed when V1 opens.

It passes: the commit check was part of §6.1's green. Mutation check: replace the `if (!commit_pages(...)) { return false; }` block with a bare `commit_pages(pages, (size_t)state_size, err);` and run **only** this test (`'--filter=ReloadPlace.RefusesAStateLargerThanTheReservation'`). `init_fails`'s sibling `init` runs, writes nothing, and fails, so the message is `fixture init failed`, which contains no `commit_pages`. Restore it. Don't run the other tests with that mutation: an engine whose `init` writes past the committed pages would crash instead of failing.

**Checkpoint.** `'--filter=ReloadPlace.*'` reports `[  PASSED  ] 3 tests.`


## 7. Plan and copy from the snapshot

After §6 the block holds V2's freshly initialized state, and V1's state survives only in the snapshot. The planner and the copier exist already: Lesson 14's `migrate_block(source_layout, source, destination_layout, destination, err)` checks both blocks against their layouts, builds the plan with Lesson 07's `build_copy_plan`, and copies every planned field or none. Lesson 14 §6.1 gave it one precondition: **source and destination must be distinct, non-overlapping ranges**. In place, they would be the same block. The snapshot turns that back into two ranges.

Why it matters, concretely. Suppose V1's `Player` were `{ hp, ammo }` at `0x0C`, and V2 grows the engine area by one word, so `Player` moves 4 bytes later, to `0x10`:

![Three byte grids from 0x08 to 0x17. V1's block and the snapshot both hold an engine word at 0x08, hp at 0x0C, and ammo at 0x10. V2's block holds 8 engine bytes, hp at 0x10, and ammo at 0x14. Copy 1 takes hp from snapshot 0x0C to block 0x10; copy 2 takes ammo from snapshot 0x10 to block 0x14. In place, copy 1 would overwrite 0x10, where ammo has not been read yet.](diagrams/18-in-place-copy.svg)

The plan is two copies in field order: `hp` from `0x0C` to `0x10`, then `ammo` from `0x10` to `0x14`. Done **inside one block**, copy 1 writes `37` over bytes `0x10`–`0x13`, which still hold V1's `ammo`. Copy 2 then reads those bytes and writes `37` into `ammo`. V2 starts with `hp = 37` and `ammo = 37`, nothing crashed, and nothing reported an error. Sorting the copies wouldn't save you in general: a field moving forward and another moving backward can each overwrite the other's source. And `memcpy` between overlapping objects is undefined behavior anyway ([C99 §7.21.2.1](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). Copying every source byte from the snapshot, which no copy writes, makes the order irrelevant.

The real fixtures fail even earlier. V2's `init` zeroed the whole block before any copy ran, so V1's `hp` at `0x0C` is already gone: that byte range is now V2's second engine word. Copying from the block would read `0`.

```c file:memory_test/reload_test.c
// ... ReloadPlace tests ...

UTEST(ReloadMigrate, CopiesFromTheSnapshot)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    ReloadSnapshot snapshot = {0};
    ASSERT_TRUE_MSG(reload_snapshot(&current, &reload, &snapshot, &err), err.message);
    EngineInstance next = {0};
    uint64_t state_size = 0;
    ASSERT_TRUE_MSG(reload_open(FIXTURE("engine_v2"), &next.module, &state_size, &err), err.message);
    ASSERT_TRUE_MSG(reload_place(&next, state_size, &current.pages, &reload, &err), err.message);

    /* Source: the snapshot. The block itself already holds V2's init. */
    EXPECT_TRUE_MSG(migrate_block(&snapshot.layout, &snapshot.state, &next.layout, &next.block, &err),
                    err.message);

    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&next, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_EQ(12, ammo);
    EXPECT_TRUE_MSG(engine_module_close(&next.module, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

This is §4 to §6 plus Lesson 14's `migrate_block`, every piece already tested, so expect it to pass on the first run: `'--filter=ReloadMigrate.*'` reports `[  PASSED  ] 1 tests.` There's no new function: the step that "procedurally generates the migration plan" is `build_copy_plan` inside `migrate_block`, fed with the snapshot's layout and V2's live layout.

**Predict, then check.** Change the second argument from `&snapshot.state` to `&current.block`: the source is now the live block, described by V1's layout. What does V2 read? Run the test.

> [!question]- Answer
> `Expected : (37) == (hp)`, `Actual : 37 vs 0`. The copy read 4 bytes at `0x0C`, which V2's `init` had just zeroed. `ammo` still reads `12`, because nothing copies over it. Restore `&snapshot.state`.

The planner's refusal works the same in place: `engine_bad` (Lesson 14's `u32 hp` candidate) makes `migrate_block` return `"layouts are incompatible"`, and §9.4 tests what the pipeline does then.


## 8. Swap: `reload_swap`

After the copy, V2 has everything. The swap makes V2 current: `current.module` and `current.block` become V2's, and V2's layout moves out of the reload arena into the layout arena. `current.pages` stays: it was always the same reservation. V1's module isn't the swap's business any more: the pipeline unloaded it in step 3, before the copy.

### 8.1 Make V2 current

```c file:memory_test/reload_test.c
// ... ReloadMigrate.CopiesFromTheSnapshot ...

UTEST(ReloadSwap, MakesV2Current)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    const PlatformPages pages = current.pages;
    /* What the pipeline has done by the time it swaps: V1's module is gone. */
    ASSERT_TRUE_MSG(engine_module_close(&current.module, &err), err.message);
    EngineInstance next = {0};
    uint64_t state_size = 0;
    ASSERT_TRUE_MSG(reload_open(FIXTURE("engine_v2"), &next.module, &state_size, &err), err.message);
    ASSERT_TRUE_MSG(reload_place(&next, state_size, &current.pages, &reload, &err), err.message);

    ASSERT_TRUE_MSG(reload_swap(&current, &next, &layouts, &err), err.message);
    /* The next reload resets this arena; the current layout must not live in it. */
    Poison(&reload);

    /* V2's read export reports ammo; V1's always reports 0. */
    int32_t hp = -1;
    int32_t ammo = 0;
    EXPECT_TRUE(current.module.is_open);
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(12, ammo);
    EXPECT_TRUE(current.block.base == pages.base);
    EXPECT_EQ(pages.reserved, current.pages.reserved);
    ASSERT_EQ((uint32_t)1, current.layout.region_count);
    EXPECT_STREQ("Player", current.layout.regions[0].name);
    EXPECT_EQ((uint64_t)16, current.layout.regions[0].offset);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

The test skips the migration on purpose: the swap doesn't care what's in the block. At the end, `engine_instance_close(&current)` is right: `current` owns the pages, and now owns V2's module.

> [!failure] Red
> `out/memory_test '--filter=ReloadSwap.*'`: the stub fails the `ASSERT_TRUE_MSG` on `reload_swap`.

> [!success] Green
> Give the layout arena V2's layout, then move V2's module and block into `current`:

```c file:memory/reload.c
bool reload_swap(EngineInstance *current, EngineInstance *next, Arena *layout_arena, Error *err)
{
    /* V1's layout dies here. V2's lives in the reload arena, which the next reload resets. */
    arena_reset(layout_arena);
    if (!snapshot_layout(&next->layout, layout_arena, &current->layout, err)) {
        return false;
    }
    current->module = next->module;
    current->block = next->block;
    return true;
}
```

`arena_reset` makes the layout arena fresh, which `snapshot_layout` requires. Copying `next->module` by value is safe because `next` is a local of the pipeline that's never used again.

### 8.2 Keep the old layout when V2's won't fit

A refused swap pauses the host, and a paused host's only description of its state is `current.layout`, in the layout arena (§1). So a swap that's going to fail must leave that arena alone.

```c file:memory_test/reload_test.c
// ... ReloadSwap.MakesV2Current ...

UTEST(ReloadSwap, KeepsTheLayoutArenaWhenV2DoesNotFit)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    ASSERT_TRUE_MSG(engine_module_close(&current.module, &err), err.message);
    EngineInstance next = {0};
    uint64_t state_size = 0;
    ASSERT_TRUE_MSG(reload_open(FIXTURE("engine_v2"), &next.module, &state_size, &err), err.message);
    ASSERT_TRUE_MSG(reload_place(&next, state_size, &current.pages, &reload, &err), err.message);
    /* Far too small for V2's layout copy. Its first 4 bytes stand for the old layout it holds. */
    Arena tiny;
    ASSERT_TRUE(arena_split(&reload, 8, 16, &tiny));
    ASSERT_TRUE(arena_alloc(&tiny, 4, 1) != NULL);

    EXPECT_FALSE(reload_swap(&current, &next, &tiny, &err));
    EXPECT_STREQ("layout arena too small", err.message);
    EXPECT_EQ((size_t)4, tiny.used);
    EXPECT_FALSE(current.module.is_open);
    EXPECT_TRUE_MSG(engine_module_close(&next.module, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

> [!failure] Red
> The message already matches, because `snapshot_layout` reports the same words, but `EXPECT_EQ((size_t)4, tiny.used)` fails: the swap reset the arena, throwing away what it held, before it found out V2's layout doesn't fit. In the host that would be the paused engine's layout.

> [!success] Green
> Measure first, with Lesson 14's `snapshot_size`, before changing anything:

```c file:memory/reload.c
bool reload_swap(EngineInstance *current, EngineInstance *next, Arena *layout_arena, Error *err)
{
    /* Measured before anything changes, so a refusal leaves the last good layout where it is. */
    if (snapshot_size(&next->layout) > layout_arena->capacity) {
        return layout_error(err, "layout arena too small");
    }
    /* V1's layout dies here. V2's lives in the reload arena, which the next reload resets. */
    arena_reset(layout_arena);
    /* Unreachable after the size check; kept so a packer bug reports instead of publishing garbage. */
    if (!snapshot_layout(&next->layout, layout_arena, &current->layout, err)) {
        return false;
    }
    current->module = next->module;
    current->block = next->block;
    return true;
}
```

`snapshot_size` counts exactly what `snapshot_layout` will use in a fresh, aligned arena (Lesson 14's `PackLayout.MeasuresWhatItFills` keeps the two in step), so once the check passes, the copy can't fail. The branch stays for the same reason as Lesson 14's `"copy out of bounds"`: no valid input reaches it, and a future bug shouldn't fail silently.

**Checkpoint.** `'--filter=ReloadSwap.*'` reports `[  PASSED  ] 2 tests.`

## 9. Back outside: the whole reload

### 9.1 Unpark the pipeline test

Delete the `UTEST_SKIP` line from `Reload.MigratesHpIntoV2InPlace`.

> [!failure] Red
> `out/memory_test '--filter=Reload.*'`: `StartHost` still fails, at the stub `reload_watch_init`.

> [!success] Green
> Chain the steps, happy path only for now: any failure just returns.

```c file:memory/reload.c
bool engine_instance_reload(EngineInstance *current, PathView source, const char *copy_path,
                            Arena *layout_arena, Arena *reload_arena, Error *err)
{
    ReloadSnapshot snapshot = {0};
    if (!reload_snapshot(current, reload_arena, &snapshot, err)) {
        return false;
    }
    /* One file name per process: the running copy must be unloaded before it is overwritten.
       Paused, the module is already closed, and this returns true at once. */
    if (!engine_module_close(&current->module, err)) {
        return false;
    }
    EngineInstance next = {0};
    uint64_t state_size = 0;
    if (!copy_file(source, path_cstr(copy_path), err) ||
        !reload_open(copy_path, &next.module, &state_size, err)) {
        return false;
    }
    if (!reload_place(&next, state_size, &current->pages, reload_arena, err) ||
        !migrate_block(&snapshot.layout, &snapshot.state, &next.layout, &next.block, err) ||
        !reload_swap(current, &next, layout_arena, err)) {
        return false;
    }
    return true;
}
```

Read it against the eight steps: the snapshot (2), the unload (3), the copy (4), the load (5), then place (6), plan and copy (7), and swap (8). Step 1 is the caller's. Then put the poll in front of it: note the time at startup, and reload from `source`. It doesn't ask yet whether the time is *new*; §10 breaks that.

```c file:memory/reload.c
// ... existing engine_instance_reload ...

bool reload_watch_init(ReloadWatch *watch, PathView source, Error *err)
{
    return file_time(source, &watch->seen, err);
}

ReloadResult reload_poll(EngineInstance *current, ReloadWatch *watch, PathView source,
                         const char *copy_path, Arena *layout_arena, Arena *reload_arena, Error *err)
{
    FileTimeStamp now = 0;
    if (!file_time(source, &now, err)) {
        return RELOAD_UNREADABLE;
    }
    (void)watch;
    if (!engine_instance_reload(current, source, copy_path, layout_arena, reload_arena, err)) {
        return RELOAD_REFUSED;
    }
    return RELOAD_SWAPPED;
}
```

`engine_instance_reload` means "reload from this file". `reload_poll` decides when. `file_time` is Lesson 01's: open, read the time, close.

Rerun `'--filter=Reload.*'`: `[  PASSED  ] 1 tests.` V2's own code reads `hp = 37` and `ammo = 12`, the block's base address never changed, and the module's name is `TEST_COPY` again. Look at the full run in `devenv` too: nothing else broke.

The happy path works. The rest of §9 calls `engine_instance_reload` directly, with a fixture as `source`: what's under test there is the reload, not when it starts. The current engine is opened straight from `FIXTURE("engine_v1")`, which is fine: the pipeline unloads whatever `current` holds, then copies over `TEST_COPY`.

### 9.2 Reset the reload arena every reload

So far every test reloaded once, from a freshly split arena. A running host reloads again and again with the same one.

```c file:memory_test/reload_test.c
// ... ReloadSwap tests ...

UTEST(Reload, ResetsTheReloadArenaEveryReload)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    ASSERT_TRUE_MSG(engine_instance_reload(&current, PATH_VIEW(FIXTURE("engine_v2")), TEST_COPY, &layouts, &reload, &err),
                    err.message);
    /* Play a little in V2, through the layout, so only migration can carry 99 back. */
    const FieldLayout *hp_field = find_field(&current.layout.regions[0], "hp");
    ASSERT_TRUE(hp_field != NULL);
    const int32_t played = 99;
    memcpy(current.block.base + current.layout.regions[0].offset + hp_field->offset, &played,
           sizeof(played));

    ASSERT_TRUE_MSG(engine_instance_reload(&current, PATH_VIEW(FIXTURE("engine_v1")), TEST_COPY, &layouts, &reload, &err),
                    err.message);

    int32_t hp = 0;
    int32_t ammo = -1;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(99, hp);
    EXPECT_EQ(0, ammo);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

V1 → V2 → V1, all under the name `TEST_COPY`. The second reload goes **backwards**: V2's `ammo` has nowhere to go in V1, and a removed field isn't an error (Lesson 07 §2.4). V1's `init` sets `hp = 37` by itself, so the test writes `99` first, through the layout and Lesson 07's `find_field`, the same way the migrator addresses fields. Only a real migration brings `99` back.

> [!failure] Red
> The second reload fails at its first step:
>
> ```text
>   Expected : true
>     Actual : false
>    Message : expected a fresh layout arena and output
> ```
>
> The reload arena still holds the first reload's snapshot and V2's layout, so `snapshot_layout` refuses it.

> [!success] Green
> Reset it at the start of every reload, Lesson 03's frame arena applied to reloads:

```c file:memory/reload.c
bool engine_instance_reload(EngineInstance *current, PathView source, const char *copy_path,
                            Arena *layout_arena, Arena *reload_arena, Error *err)
{
    /* The last reload's snapshot and V2 layout are dead: nothing outside a reload points here. */
    arena_reset(reload_arena);
    // ... existing snapshot, unload, copy, open, place, migrate, and swap ...
}
```

The reset is safe for exactly the reason §8 copies V2's layout out: after a swap, `current.layout` lives in the layout arena, so nothing that outlives a reload points into the reload arena. Try the other order as a check: comment out the `snapshot_layout` copy in `reload_swap` and set `current->layout = next->layout;` instead. `ReloadSwap.MakesV2Current` fails at `EXPECT_STREQ("Player", ...)` after `Poison` (on clang: `Actual : "ÍÍÍÍ..."` or similar `0xCD` bytes). Restore it.

### 9.3 Resume with the next good build

Now the other path. A refused build pauses the host; the next good one must bring it back.

```c file:memory_test/reload_test.c
// ... Reload.ResetsTheReloadArenaEveryReload ...

UTEST(Reload, ResumesWithTheNextGoodBuild)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);

    EXPECT_FALSE(engine_instance_reload(&current, PATH_VIEW(FIXTURE("init_fails")), TEST_COPY, &layouts, &reload, &err));
    EXPECT_STREQ("fixture init failed", err.message);
    /* Paused: V1 was unloaded before the copy, and nothing replaced it. */
    EXPECT_FALSE(current.module.is_open);

    /* The next build is good: the paused host continues from V1's state. */
    ASSERT_TRUE_MSG(engine_instance_reload(&current, PATH_VIEW(FIXTURE("engine_v2")), TEST_COPY, &layouts, &reload, &err),
                    err.message);
    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_EQ(12, ammo);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

`init_fails` (Lesson 14 §5.2) reports a 4-byte state and an `init` that writes nothing and always fails, so V1's bytes are still in the block.

**Predict:** the first reload failed in `reload_place`, and the `||` chain just returned. What happened to `init_fails`'s module, and what does that do to the second reload?

> [!failure] Red
> On Windows, the second reload can't even copy:
>
> ```text
>    Message : copy_file: CopyFileW("out\fixtures\engine_v2.dll", "out\reload_test\engine_copy.dll") failed, err=32
> ```
>
> The refused candidate is still loaded from `TEST_COPY`, so Windows won't overwrite it. On Linux the copy succeeds (it renames a new file over the name), but `dlopen` hands back the still-loaded `init_fails` image for that path, and the message is `fixture init failed` again. Either way, one refused build would stop every later reload. The other `Reload` tests that run after this one may fail the same way while it's red.

> [!success] Green
> Close V2's module on every failure after `reload_open`, with a separate `Error` so the close can't overwrite the reason the reload failed:

```c file:memory/reload.c
    if (!reload_place(&next, state_size, &current->pages, reload_arena, err) ||
        !migrate_block(&snapshot.layout, &snapshot.state, &next.layout, &next.block, err) ||
        !reload_swap(current, &next, layout_arena, err)) {
        Error close_err;
        /* err already says what failed; a second error here would only hide it. */
        engine_module_close(&next.module, &close_err);
        return false;
    }
```

The earlier failures need nothing: when `copy_file` fails, nothing was loaded, and `reload_open` unloads a candidate it refuses (§5.2).

### 9.4 Pause with V1's bytes when the plan is refused

```c file:memory_test/reload_test.c
// ... Reload.ResumesWithTheNextGoodBuild ...

UTEST(Reload, PausesWithV1sBytesWhenThePlanIsRefused)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);

    EXPECT_FALSE(engine_instance_reload(&current, PATH_VIEW(FIXTURE("engine_bad")), TEST_COPY, &layouts, &reload, &err));
    EXPECT_STREQ("layouts are incompatible", err.message);

    /* Paused. There is no module to ask, so read hp through V1's layout, as the next reload will. */
    EXPECT_FALSE(current.module.is_open);
    const FieldLayout *hp_field = find_field(&current.layout.regions[0], "hp");
    ASSERT_TRUE(hp_field != NULL);
    int32_t hp = 0;
    memcpy(&hp, current.block.base + current.layout.regions[0].offset + hp_field->offset, sizeof(hp));
    EXPECT_EQ(37, hp);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

**Predict:** the plan was refused before any field was copied. What does V1's layout find at `hp`?

> [!failure] Red
> ```text
>   Expected : (37) == (hp)
>     Actual : 37 vs 0
> ```
>
> `engine_bad`'s `init` rewrote the whole block. V1's layout says `hp` is at `0x0C`, and in `engine_bad`'s block that's its second engine word, `0`. The layout is still V1's; the bytes under it aren't. The next reload would snapshot this block through V1's layout and migrate `0` as if it were V1's `hp`.

> [!success] Green
> Copy the snapshot's bytes back over the block before closing V2:

```c file:memory/reload.c
    /* From here on the block may hold V2's bytes: every failure restores V1's. */
    if (!reload_place(&next, state_size, &current->pages, reload_arena, err) ||
        !migrate_block(&snapshot.layout, &snapshot.state, &next.layout, &next.block, err) ||
        !reload_swap(current, &next, layout_arena, err)) {
        memcpy(current->block.base, snapshot.state.base, snapshot.state.capacity);
        Error close_err;
        /* err already says what failed; a second error here would only hide it. */
        engine_module_close(&next.module, &close_err);
        return false;
    }
```

The restore writes V1's 16 bytes. Anything V2 wrote past them stays in the committed pages and is never read: V1's block is still 16 bytes. The commit also stays, since a commit never shrinks (Lesson 01); the next reload reuses it. When the restore runs after `reload_place` failed at `commit_pages`, the block was never touched, and copying the same bytes back is harmless.

The block and `current.layout` now agree again, which is everything a paused host is: the next reload snapshots them like a running engine's.

**Checkpoint.** `'--filter=Reload.*'` reports `[  PASSED  ] 4 tests.` The full run in `devenv`: the whole suite passes, with no `[  SKIPPED ]` line.

> [!tip] Optional refactor: `engine_instance_open` is `reserve` plus two steps
> `reload_open` repeats the checks inside Lesson 14's `engine_instance_open`, and `reload_place` repeats its commit, `init`, and capture. With the suite green, you can say so in code. Replace the body of `engine_instance_open` in `engine_host.c`, and add `#include "reload.h"` after `#include "engine_host.h"` there:
>
> ```c file:memory/engine_host.c
> bool engine_instance_open(const char *path, Arena *layout_arena, EngineInstance *out, Error *err)
> {
>     *out = (EngineInstance){0};
>     uint64_t state_size = 0;
>     if (!reload_open(path, &out->module, &state_size, err)) {
>         return false;
>     }
>     Error close_err;
>     /* Each failure below has already written err; close_err only keeps it from being overwritten. */
>     if (!reserve_pages(ENGINE_RESERVE_BYTES, &out->pages, err) ||
>         !reload_place(out, state_size, &out->pages, layout_arena, err)) {
>         engine_instance_close(out, &close_err);
>         return false;
>     }
>     return true;
> }
> ```
>
> Lesson 14's seven `EngineInstance.*` tests are the safety net; rerun them, then the whole suite. Opening and reloading are now visibly the same steps, minus the reservation and plus the snapshot, unload, copy, migrate, and swap. The cost is a dependency: anything that compiles `engine_host.c` must now compile `reload.c` too. The test program already does, and §12 adds it to `HOST_SOURCES`.


## 10. Reload once per build

`reload_poll` now reloads on every poll. These tests ask the host's question: is this build news? They form their own set, `ReloadPoll.*`. Run it with `out/memory_test '--filter=ReloadPoll.*'` (Windows: `out\memory_test.exe --filter=ReloadPoll.*`).

### 10.1 Do nothing while the time is unchanged

This is the host's normal state, four times a second for hours: `engine.dll` is the build that's already running.

```c file:memory_test/reload_test.c
// ... Reload tests ...

UTEST(ReloadPoll, DoesNothingWhileTheTimeIsUnchanged)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    Error err = {0};
    EngineInstance current = {0};
    ReloadWatch watch = {0};
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_v1"), &err), err.message);
    ASSERT_TRUE_MSG(StartHost(&layouts, &current, &watch, &err), err.message);

    ReloadResult first = reload_poll(&current, &watch, PATH_VIEW(TEST_SOURCE), TEST_COPY, &layouts, &reload, &err);
    ReloadResult second = reload_poll(&current, &watch, PATH_VIEW(TEST_SOURCE), TEST_COPY, &layouts, &reload, &err);

    EXPECT_TRUE(first == RELOAD_NOTHING_NEW);
    EXPECT_TRUE(second == RELOAD_NOTHING_NEW);
    /* No reload started: nothing was snapshotted into the reload arena. */
    EXPECT_EQ((size_t)0, reload.used);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

> [!failure] Red
> Both result checks and the `reload.used` check fail: each poll reloaded V1 into itself.

> [!success] Green
> Compare with the time the host last acted on, and record the new one after a swap:

```c file:memory/reload.c
    FileTimeStamp now = 0;
    if (!file_time(source, &now, err)) {
        return RELOAD_UNREADABLE;
    }
    if (now == watch->seen) {
        return RELOAD_NOTHING_NEW;
    }
    if (!engine_instance_reload(current, source, copy_path, layout_arena, reload_arena, err)) {
        return RELOAD_REFUSED;
    }
    watch->seen = now;
    return RELOAD_SWAPPED;
```

Delete the `(void)watch;` line. The comparison is "different", not "later", as in Lesson 01 §4.8: a copy keeps its source's time on Windows, so an `engine.dll` restored from somewhere else can be older than the one it replaces, and it's still news.

### 10.2 Don't retry a refused build

```c file:memory_test/reload_test.c
// ... ReloadPoll.DoesNothingWhileTheTimeIsUnchanged ...

UTEST(ReloadPoll, DoesNotRetryARefusedBuild)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    Error err = {0};
    EngineInstance current = {0};
    ReloadWatch watch = {0};
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_v1"), &err), err.message);
    ASSERT_TRUE_MSG(StartHost(&layouts, &current, &watch, &err), err.message);
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_bad"), &err), err.message);

    ReloadResult refused = reload_poll(&current, &watch, PATH_VIEW(TEST_SOURCE), TEST_COPY, &layouts, &reload, &err);
    EXPECT_TRUE(refused == RELOAD_REFUSED);
    EXPECT_STREQ("layouts are incompatible", err.message);
    /* A quarter of a second later the same refused engine.dll is still there. */
    ReloadResult again = reload_poll(&current, &watch, PATH_VIEW(TEST_SOURCE), TEST_COPY, &layouts, &reload, &err);
    EXPECT_TRUE(again == RELOAD_NOTHING_NEW);

    /* Paused, with V1's bytes. */
    EXPECT_FALSE(current.module.is_open);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

> [!failure] Red
> `EXPECT_TRUE(again == RELOAD_NOTHING_NEW)` fails. A host would copy, load, refuse, and unload the same build four times a second, printing a line each time, until you saved something else.

> [!success] Green
> Move the `seen` line above the attempt, so a refused build counts as acted on. This is the finished function:

```c file:memory/reload.c
ReloadResult reload_poll(EngineInstance *current, ReloadWatch *watch, PathView source,
                         const char *copy_path, Arena *layout_arena, Arena *reload_arena, Error *err)
{
    FileTimeStamp now = 0;
    if (!file_time(source, &now, err)) {
        return RELOAD_UNREADABLE;
    }
    if (now == watch->seen) {
        return RELOAD_NOTHING_NEW;
    }
    /* Recorded before the attempt: a refused build is not tried again until the builder replaces it. */
    watch->seen = now;
    if (!engine_instance_reload(current, source, copy_path, layout_arena, reload_arena, err)) {
        return RELOAD_REFUSED;
    }
    return RELOAD_SWAPPED;
}
```

Remembering one time is enough because there's only one `engine.dll`. A fixed engine arrives as a new `engine.dll` with a new time, never as the old one again.

### 10.3 Resume when the next build appears

```c file:memory_test/reload_test.c
// ... ReloadPoll.DoesNotRetryARefusedBuild ...

UTEST(ReloadPoll, ResumesWhenTheNextBuildAppears)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    Error err = {0};
    EngineInstance current = {0};
    ReloadWatch watch = {0};
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_v1"), &err), err.message);
    ASSERT_TRUE_MSG(StartHost(&layouts, &current, &watch, &err), err.message);
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_bad"), &err), err.message);
    EXPECT_TRUE(reload_poll(&current, &watch, PATH_VIEW(TEST_SOURCE), TEST_COPY, &layouts, &reload, &err) == RELOAD_REFUSED);

    /* You fix the schema and save: a new engine.dll. */
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_v2"), &err), err.message);
    ReloadResult result = reload_poll(&current, &watch, PATH_VIEW(TEST_SOURCE), TEST_COPY, &layouts, &reload, &err);
    ASSERT_TRUE_MSG(result == RELOAD_SWAPPED, err.message);

    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_EQ(12, ammo);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

It passes on its first run: §9 made the pipeline resume, and §10.2 recorded the refused build's time, not a time that blocks the next one. Prove it can fail with the tempting wrong rule, "a paused host waits": add `if (!current->module.is_open) { return RELOAD_NOTHING_NEW; }` after the `file_time` check. Only this test goes red, at the `ASSERT_TRUE_MSG` on the second poll. Remove it.

### 10.4 Report an unreadable `engine.dll`

```c file:memory_test/reload_test.c
// ... ReloadPoll.ResumesWhenTheNextBuildAppears ...

UTEST(ReloadPoll, ReportsAMissingEngine)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    Error err = {0};
    EngineInstance current = {0};
    ReloadWatch watch = {0};
    ASSERT_TRUE_MSG(Publish(FIXTURE("engine_v1"), &err), err.message);
    ASSERT_TRUE_MSG(StartHost(&layouts, &current, &watch, &err), err.message);

    ReloadResult result = reload_poll(&current, &watch, PATH_VIEW("out/reload_test/never_built.dll"), TEST_COPY,
                                      &layouts, &reload, &err);

    EXPECT_TRUE(result == RELOAD_UNREADABLE);
    EXPECT_TRUE_MSG(strstr(err.message, "never_built.dll") != NULL, err.message);
    /* Nothing changed: the engine still runs. */
    EXPECT_TRUE(current.module.is_open);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

It passes at once too. Mutation check: return `RELOAD_NOTHING_NEW` in place of `RELOAD_UNREADABLE`. The first check goes red: a host would sit silent after someone deleted `out/`. Restore it.

**Checkpoint.** `'--filter=ReloadPoll.*'` reports `[  PASSED  ] 4 tests.` and the full run in `devenv` passes everything, with no `[  SKIPPED ]` line.

**If a `Reload` or `ReloadPoll` test fails early**, at an `ASSERT`, it returns without closing what it opened, and on Windows the next test that copies over `TEST_COPY` then fails with `err=32`. Fix the first failure in the list; the rest usually follow.

## 11. `devenv` builds only the DLL when you save the engine

The runtime half is proven: replace `engine.dll` under a host and it does the right thing. Lesson 17's `devenv` already replaces it on every save, but it builds everything to get there. Now a save inside `engine/` should build only the DLL. That's the loop you already have, with a second set of directories.

| Set | Directories | On a settled change |
| --- | --- | --- |
| everything | `.`, `memory`, `memory_test` (and any you added in Lesson 14) | compile the builder, run `build.exe`; if green, call the test program |
| engine | `engine` | run `build.exe build_dll`, and stop there |

The second row ends at the build. `devenv` doesn't load the DLL and doesn't tell the host anything. The builder replaces `out/engine.dll`, and that's the whole handover. ([Lesson 19](19-devenv-tutorial.md) makes `devenv` start the host process; the handover stays the same.)

Each set needs its own `built`, `previous`, and `current`, so saving an engine source never builds or runs the tests. (The other way round isn't true: a full build publishes the engine too.) Move those three arrays, with the directories and the action, into a `WatchSet`. The body of the old loop becomes `watch_set_poll`. Here is the whole file:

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
}
/* Only the hot-reloaded DLL. devenv never loads it; a running host notices it. */
static void build_engine(void)
{
    if (step(S(BUILDER_EXE " build_dll"))) {
        printf("==== PUBLISHED: a running host picks it up ====\n");
    } else {
        printf("==== FAIL: engine not published, a running host keeps its engine ====\n");
    }
}
static WatchSet everything = { .directories = { ".", "memory", "memory_test" }, .count = 3, .on_change = build_everything };
static WatchSet engine = { .directories = { "engine" }, .count = 1, .on_change = build_engine };
int main(void)
{
    Error err = {0};
    if (!create_directory(PATH_VIEW("out"), &err)) {
        printf("devenv: %s\n", err.message);
        return 1;
    }
    if (!load_env()) {
        printf("devenv: no compiler\n");
        return 1;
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

- **No decision is new.** `directory_time`, `should_rebuild`, and `first_changed` are Lesson 04's tested functions. `WatchSet` only lets the loop body run twice.
- **`on_change` is a function pointer** because the two sets differ in exactly two things: what they watch, and what a settled change runs.
- **Both sets build at startup**, because both `built` arrays start at zeros. The full build goes first and publishes the engine; then `build_dll` publishes it again. The second one is redundant and harmless: a running host reloads the same code and keeps its state.
- **`build_dll` doesn't compile the builder first.** The full set did, at startup and whenever a builder source changed, and skipping it is what keeps the reload fast. If `build.c` is broken, `build_dll` keeps running the last builder that compiled.
- **The unused entries of the arrays stay 0.** `should_rebuild` and `first_changed` get `set->count`, so they never look at them. If you added directories in Lesson 14, set `.count` to match; `MAX_DIRECTORIES` must hold them all.

**Checkpoint.** `devenv.c` changed: stop `devenv`, run the bootstrap script, and start `.\devenv.exe` (POSIX: `./devenv`). No host is needed. It builds everything and runs the tests, then builds the engine DLL again. Save `engine/engine.c` unchanged. Expect the compiler's output between these lines:

```text
==== engine changed ====
build: engine out\engine.dll (from out\engine_build_1733300000.dll)
==== PUBLISHED: a running host picks it up ====
```

Delete a semicolon in `engine.c` and save: the compiler's error, `build: compiling the engine failed (exit code 2)`, then `==== FAIL: engine not published, a running host keeps its engine ====`. `dir out\engine.dll` shows the time of the last good build. Put the semicolon back and save.

## 12. The host loop

Everything the loop decides is tested: `reload_poll` decides when to reload, and does it, or pauses. What's left is sleeping, printing, and calling the engine once a frame while it isn't paused. Like `devenv`'s loop, it has no unit test; the checkpoint runs it for real.

### 12.1 Rewrite `host.c`

[Lesson 17 §7.2](17-builder-tutorial.md#7.2%20%60host.c%60)'s `host.c` copies `engine.dll` to its own `engine_<pid>.dll`, opens the copy, ticks it three times, and exits. Keep its startup, note `engine.dll`'s time before the copy, and turn the three ticks into a loop that polls. Replace the file:

```c file:host.c
#include "memory/engine_host.h"
/* Only for ENGINE_DLL. The host links no builder code. */
#include "memory/builder.h"
#include "memory/reload.h"

#include <stdio.h>

/* One frame at about 60 updates a second. */
#define FRAME_MS 16
/* Look at engine.dll's time every 15 frames, about four times a second. */
#define POLL_FRAMES 15
/* Print the frame count about once a second. */
#define PRINT_FRAMES 60

typedef uint32_t (ENGINE_CALL *UpdateFn)(void *state);

/* NULL while the host is paused: there is no module to call. */
static UpdateFn find_update(EngineInstance *engine)
{
    if (!engine->module.is_open) {
        return NULL;
    }
    return (UpdateFn)library_symbol(&engine->module.library, "engine_update");
}

int main(void)
{
    Error err = {0};
    /* This process's own copy: the builder can replace engine.dll while the copy is loaded. */
    char copy_path[256];
    if (!engine_copy_path(current_process_id(), copy_path, sizeof(copy_path), &err)) {
        printf("host: %s\n", err.message);
        return 1;
    }
    /* The time first, then the copy: a build that lands in between is reloaded once more, never missed. */
    ReloadWatch watch = {0};
    if (!reload_watch_init(&watch, PATH_VIEW(ENGINE_DLL), &err) ||
        !copy_file(PATH_VIEW(ENGINE_DLL), path_cstr(copy_path), &err)) {
        printf("host: %s (no engine built yet; is devenv running?)\n", err.message);
        return 1;
    }

    PlatformPages pages = {0};
    /* shortcut: an 8 MB reload arena caps the engine's state at a little under 8 MB; grow it with the state. */
    size_t bytes = 16u << 20;
    if (!reserve_pages(bytes, &pages, &err) || !commit_pages(&pages, bytes, &err)) {
        printf("host: %s\n", err.message);
        return 1;
    }
    Arena arena;
    arena_init(&arena, pages.base, pages.committed);
    Arena layouts;
    Arena reload;
    if (!arena_split(&arena, 64u << 10, 16, &layouts) || !arena_split(&arena, 8u << 20, 16, &reload)) {
        printf("host: the host arena is too small\n");
        return 1;
    }

    EngineInstance engine = {0};
    if (!engine_instance_open(copy_path, &layouts, &engine, &err)) {
        printf("host: %s: %s\n", copy_path, err.message);
        return 1;
    }
    UpdateFn update = find_update(&engine);
    if (update == NULL) {
        printf("host: %s has no engine_update\n", copy_path);
        return 1;
    }
    printf("host: running %s as %s, Ctrl+C to stop\n", ENGINE_DLL, copy_path);

    bool waiting = false;
    for (uint64_t tick = 1;; tick += 1) {
        if ((tick % POLL_FRAMES) == 0) {
            ReloadResult result = reload_poll(&engine, &watch, PATH_VIEW(ENGINE_DLL), copy_path, &layouts, &reload, &err);
            if (result == RELOAD_UNREADABLE) {
                /* engine.dll is gone, usually because out/ was cleaned; say so once. */
                if (!waiting) {
                    printf("host: waiting for %s\n", err.message);
                    waiting = true;
                }
            } else {
                waiting = false;
            }
            if (result == RELOAD_SWAPPED) {
                printf("host: reloaded %s\n", ENGINE_DLL);
            }
            if ((result == RELOAD_REFUSED) && engine.module.is_open) {
                printf("host: kept the running engine: %s\n", err.message);
            }
            if ((result == RELOAD_REFUSED) && !engine.module.is_open) {
                printf("host: paused: %s. Fix the engine and save; the state waits.\n", err.message);
            }
            if ((result == RELOAD_SWAPPED) || (result == RELOAD_REFUSED)) {
                /* The module changed or is gone: never call through the old one's pointer. */
                update = find_update(&engine);
                if (engine.module.is_open && (update == NULL)) {
                    printf("host: %s has no engine_update\n", copy_path);
                    return 1;
                }
            }
        }
        /* Paused: keep polling, don't tick. */
        if (update != NULL) {
            uint32_t frame = update(engine.block.base);
            if ((frame % PRINT_FRAMES) == 0) {
                printf("host: frame %u\n", (unsigned)frame);
            }
        }
        /* When stdout is a pipe or file it is fully buffered; show this frame's output now. */
        fflush(stdout);
        sleep_ms(FRAME_MS);
    }
}
```

What changed from Lesson 17's version, and why:

- **The poll is the only new idea, and the tests already call it.** `reload_watch_init` before the copy, `reload_poll` every few frames: the same calls as `StartHost` and `Reload.MigratesHpIntoV2InPlace`, with `PATH_VIEW(ENGINE_DLL)` and the host's own copy where the test passes `PATH_VIEW(TEST_SOURCE)` and `TEST_COPY`.
- **No `run_process`, no source path.** The host can't tell a full build from a `build_dll`. A host shipped without a compiler would run this same code.
- **Two arenas instead of one.** Lesson 17's 64 KB arena held the layout snapshot for the life of the process. Now there are §1's two lifetimes: `layouts` for the current module's layout, `reload` for one reload's scratch, both split from one 16 MB host reservation. The engine's block is still its own 32 GB reservation, made once by `engine_instance_open`; every reload commits inside it, and `engine.block.base` never changes for the life of the process.
- **Paused means `update == NULL`.** The loop keeps running, so the host keeps polling, and the frame count stays where it stopped because nothing calls `engine_update`. The two refusal lines tell the cases apart: before the unload (the old engine still runs) and after it (paused).
- **The host still never reads `frame`.** It prints what `engine_update` returns, every 60th frame, so a reload that loses the count shows up as the numbers starting over.
- **The engine keeps running while the compiler works.** The compile happens in another process. The only frame that stalls is the one that snapshots, copies, loads, migrates, and swaps.
- **`update` is looked up again after every attempt.** After a swap, the old pointer points into an unloaded image; calling it would jump into unmapped code. After a refusal it's either the same function or `NULL`.
- **No `engine_instance_close` at the end.** The loop only ends with Ctrl+C, and the OS unmaps everything when the process exits. The copy, `engine_<pid>.dll`, stays behind on disk.

### 12.2 Add the new sources to the host build

`host.c` now calls `reload_poll` (in `reload.c`) and, through the pipeline, `migrate_block` and the `build_copy_plan` it calls (in `memory.c`). Append both to [Lesson 17 §7.3](17-builder-tutorial.md#7.3%20%60host_compile_command%60%20and%20%60build_host%60)'s list, before `PLATFORM_SOURCE`:

```c file:memory/builder.c
#define HOST_SOURCES                \
    "host.c",                       \
    LIBRARY "engine_host.c",        \
    LIBRARY "layout_snapshot.c",    \
    LIBRARY "arena.c",              \
    LIBRARY "reload.c",             \
    LIBRARY "memory.c",             \
    PLATFORM_SOURCE
```

`builder.c` still isn't there. Save: the full build ends with `build: host out\engine.exe` (POSIX: `out/engine`). The host should build with `/W4` (or `-Wall -Wextra -pedantic`) and no warnings. An undefined `reload_poll` or `migrate_block` (MSVC: `LNK2019: unresolved external symbol`) means one of the two lines is missing.

### 12.3 Checkpoint: keep the frame count alive across a schema change

Two terminals, both in the repository root:

```text
terminal 1:  out\engine.exe      (POSIX: out/engine)
terminal 2:  .\devenv.exe        (POSIX: ./devenv), if it isn't already running
```

1. Terminal 1 prints `host: running out\engine.dll as out\engine_84500.dll, Ctrl+C to stop` (your process id differs), then a `frame` line about once a second. Terminal 2 builds everything, runs the tests, builds the DLL, and waits.
2. **Add a field** in front of `frame` in `engine/engine.mem` and save:

   ```text file:engine/engine.mem
   struct Game {
       i32 lives
       u32 frame
       i32 hp
   }
   ```

   `frame` moves from offset 0 to offset 4, and `hp` from 4 to 8. That's the in-place copy from §7: V2's `init` zeroes the block, and the plan copies `frame` and `hp` by name from the snapshot to their new offsets. `lives` is new, so it keeps V2's default.
3. **Make an incompatible change**: change `u32 frame` to `i32 frame` and save. The engine still compiles; the plan refuses the kind change, and the host pauses.
4. Change it back to `u32`, save, and watch the host resume. Stop both with Ctrl+C.

> [!success] Green
> Expected, for steps 2 to 4. Your numbers differ, and `cl` and `link` print extra lines in terminal 2:
>
> ```text
> terminal 2 (devenv)                                    terminal 1 (engine.exe)
>                                                        host: frame 120
> ==== engine changed ====
> build: engine out\engine.dll (from out\engine_build_1733300000.dll)
> ==== PUBLISHED: a running host picks it up ====
>                                                        host: reloaded out\engine.dll
>                                                        host: frame 180
>                                                        host: frame 240
> ==== engine changed ====
> build: engine out\engine.dll (from out\engine_build_1733300000.dll)
> ==== PUBLISHED: a running host picks it up ====
>                                                        host: paused: layouts are incompatible. Fix the engine and save; the state waits.
> ==== engine changed ====
> build: engine out\engine.dll (from out\engine_build_1733300000.dll)
> ==== PUBLISHED: a running host picks it up ====
>                                                        host: reloaded out\engine.dll
>                                                        host: frame 300
> ```
>
> After the first reload the count continues at 180, not 60: V2's `init` set `frame` to `0`, and the migration copied the old value over it. After the second, the *build* succeeded, so `devenv` says PUBLISHED; the *reload* was refused, so the host says so once and stops counting. Those are two different verdicts from two different programs. After the third, the count continues from where it paused, not from 0: the paused block still held it.

> [!note] What was run for this lesson
> On Windows with MSVC (Visual Studio 18, `/std:c11 /W4`, no warnings): the snippets of Lessons 00 to 19 were assembled in a scratch directory in lesson order, with the steps that are given only in prose applied by hand, and built by `build.exe`. Every suite from Lessons 14 to 18 passes, at the counts the checkpoints give: `ReloadSnapshot` 4, `ReloadOpen` 4, `ReloadPlace` 3, `ReloadMigrate` 1, `ReloadSwap` 2, `Reload` 4, `ReloadPoll` 4. Only the final code was run, so the reds along the way and the mutation checks were not. §13 was run by a script instead of two terminals, on Lesson 17's `engine.mem` (`u32 frame`, `i32 hp`): with `engine.exe` running, `build.exe build_dll` republished the unchanged engine (`host: reloaded out\engine.dll`, and the frame count went on from 120 to 180), then `u32 frame` changed to `i32 frame` (`host: paused: layouts are incompatible. Fix the engine and save; the state waits.`), then back to `u32` (`host: reloaded out\engine.dll`, and the count went on from before the pause). The same build on Linux (WSL, gcc 13, `-std=c99 -Wall -Wextra`, no warnings) passes the same suites, and the same scripted run reloaded, paused on `i32 frame`, and resumed, with the count going on through all three. Later, §13 was also run as written, on Windows: `.\devenv.exe watch` and `out\engine.exe` running together and `engine/engine.mem` saved three times. Adding `i32 lives` reloaded with the count going on (180, then 240), `i32 frame` paused the host while `devenv` still said PUBLISHED, and `u32` again resumed it from the paused count (360, then 420). The same run on Linux (WSL, gcc 13, `./devenv watch` and `out/engine`) gave the same three verdicts. Not run: raddbg attached, and macOS. Measured earlier, on the mechanism alone: copying over a loaded DLL fails with `err=32` (seen again with `CopyFileW` in the run above, when a test left a copy loaded); a rename over a file someone has open fails with `err=5` and succeeds once it's closed; a Windows copy keeps the source's write time. On Linux, `dlopen` of the same path while an old handle was open returned the old image.

**Predict, then check.**

1. Leave the host running and save a test file, not an engine file. Does the host reload? (Yes. A full build publishes the engine too, and the host watches `engine.dll`, not why it changed. The code is identical, so the count carries on.)
2. While a slow engine build runs, do `host: frame` lines stop? (No. The compiler is in another process, and `engine.dll` changes only when the rename at the very end replaces it.)
3. After step 3's refused build, quit the host and start it again without saving anything. What does it run, and with what count? (The refused `i32 frame` build, starting from `0`. `engine.dll` is the newest *successful build*, whether or not a running host accepted it, and state lives in the host's pages: a new process has new pages.)
4. Start a second `out\engine.exe` in a third terminal and save `engine.c`. (Both reload, each from its own `engine_<pid>.dll`, and each keeps its own count.)

Common failures:

- **`host: copy_file: ... (no engine built yet; is devenv running?)`**: there's no `out\engine.dll` yet. Start `devenv` and wait for a green build.
- **`devenv` says PUBLISHED and the host says nothing**: the host was started from another directory, so `out\engine.dll` names a different file, or it's an old `engine.exe` that only ticks three times. Close it and start `out\engine.exe` again from the repository root.
- **Nothing happens in `devenv` after a save**: the file isn't directly inside a watched directory, or isn't a `.c`, `.h`, `.mem`, or `.inc` file. Add its directory to the set, stop `devenv`, run the bootstrap script, and start it again.
- **`LNK1104` or `LNK1168`, can't open `devenv.exe`**, in the bootstrap script: `devenv` is still running. Stop it with Ctrl+C first. The host doesn't have this problem, because the builder renames a running one out of the way (Lesson 17 §7.3).
- **Don't stop yours with `taskkill /im devenv.exe`.** Visual Studio's IDE is also called [`devenv.exe`](https://learn.microsoft.com/en-us/visualstudio/ide/reference/devenv-command-line-switches), and `/im` matches every process with that name. Use Ctrl+C in its terminal.
- **`host: waiting for ...engine.dll...`**: `out\engine.dll` was deleted while the host runs, usually by cleaning `out\`. The host keeps running its copy; the next build creates `engine.dll` with a new time, and the host reloads it.
- **`out\` fills up with `engine_<pid>.dll` files.** Every host stopped with Ctrl+C leaves its copy behind. Delete them while no host is running.

On Windows the count climbs more slowly: [`Sleep`](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-sleep) rounds to the system timer's resolution, so 16 ms is often closer to 31, and a poll every 15 frames is closer to half a second.

## What you proved

- **The tests replicate the host.** `Reload.MigratesHpIntoV2InPlace` publishes an `engine.dll`, starts the way `host.c` starts, and calls `reload_poll`. V2's own code then reads `hp = 37` and `ammo = 12` at the same base address, loaded from the same file name.
- **A reload is eight steps in a forced order**: notice, `reload_snapshot`, unload, `copy_file`, `reload_open`, `reload_place`, `migrate_block` from the snapshot, `reload_swap`. One file name means the old module has to be gone before the new one can be copied and loaded.
- **The host migrates; the engine doesn't.** V2's `engine_init` only writes its own defaults, and the host's `migrate_block` carries the old values over by name.
- **One build, one attempt.** `ReloadPoll.*` pins down that an unchanged time does nothing, a refused build isn't retried, the next build resumes a paused host, and a missing `engine.dll` is reported.
- **Lifetimes decide where every byte goes.** The snapshot and V2's trial layout live in a reload arena reset at the start of every reload; the current layout lives in a layout arena reset only at a swap. `Reload.ResetsTheReloadArenaEveryReload` reloads V1 → V2 → V1 with one pair of arenas.
- **In place is safe because the copies read the snapshot.** V2's `init` rewrites the block before the plan exists, and copying from the block would read `0` (§7).
- **A failure after the unload pauses with V1's state intact**: V1's bytes back in the block, V1's layout in the layout arena, the candidate unloaded (`init_fails`, `engine_bad`, a layout arena too small). A failed *build* never reaches the host at all, because it never replaces `engine.dll`.
- **Building and reloading are separate programs.** `devenv` turns a save into a new `engine.dll`; `engine.exe` turns a new `engine.dll` into migrated state. Neither tells the other what to do.

What you haven't proved: the reload code here hasn't been run as a whole (see the note in §12.3), and the two loops have no unit tests, only the manual run. A state bigger than the 8 MB reload arena is refused before the unload, so the old engine keeps running rather than reloading. A paused host can't run the engine at all until a good build arrives; Lesson 14's side-by-side load would have let V1 keep running, at the price of a new file name for every build. And nothing checks that V2's `engine_update` is compatible with V1's: the host trusts the ABI version.

Next: [19 · `devenv`](19-devenv-tutorial.md) improves it once more: one command opens your editor, the host, and the debugger. Arrays ([Lesson 15](15-array-migration-tutorial.md)) go through this same pipeline unchanged, because `migrate_block` already copies whatever the plan says.

## Sources and further reading

- Microsoft, [`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc): committing an already-committed page "does not cause the function to fail", which is what lets V2 commit inside V1's range without disturbing it.
- Microsoft, [`LoadLibraryA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibrarya): loading a module that's already loaded returns the existing one, which is why the host unloads its copy before it loads the new one under the same name.
- The Open Group, [`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html): "only a single copy of an executable object file shall be brought into the address space", the POSIX side of the same rule.
- WG14, [C99 draft N1256](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf): §7.21.2.1 for why `memcpy` between overlapping objects is undefined.
- sheredom, [`utest.h`](https://github.com/sheredom/utest.h): `UTEST_SKIP` for parked tests.
- Ryan Fleury, [Untangling Lifetimes: The Arena Allocator](https://www.rfleury.com/p/untangling-lifetimes-the-arena-allocator): the per-lifetime arenas §1 applies to a reload.
- Casey Muratori, [Handmade Hero](https://handmadehero.org/): the episodes on live code editing load a copy of the game DLL so the compiler can overwrite the original, the same reason the host here loads `engine_<pid>.dll`.
