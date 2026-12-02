# 18 · Reload pipeline: rebuild, snapshot, load side by side, plan, migrate in place

> [!info] What you'll accomplish
> 🔨 **Rebuild** the engine through an injected build step: the tests hand in a fake that returns a prebuilt fixture, and `devenv` hands in the real `build engine`.
>
> 📸 **Snapshot** V1's layout and state bytes into a reload arena that is reset at the start of every reload.
>
> 🔗 **Load** V2 beside V1 and check it, while V1 stays loaded and current.
>
> ➡️ **Migrate in place**: commit V2's size in V1's reservation, let V2 initialize the same block, and copy the planned fields from the snapshot.
>
> ↩️ **Roll back** any failure: V2 unloads, the snapshot bytes go back into the block, and V1 keeps running.
>
> 🔁 **Run** the loop: `devenv` watches `engine/`, reloads on every save, and keeps the engine's frame count alive across a schema change.

**Prerequisites.** Finish [03 · Lifetimes](03-lifetimes-tutorial.md), [04 · Test watch](04-test-watch-tutorial.md), [07 · Copy plan](07-copy-plan-tutorial.md), [09 · Live layout](09-live-layout-tutorial.md), [13 · Codegen](13-c-codegen-tutorial.md), [14 · DLL migration](14-dll-migration-tutorial.md), and [17 · Builder](17-builder-tutorial.md). `build.exe` (Windows) or `./build` (POSIX) passes every test, including Lesson 14's `EngineInstance.*` and `DllMigration.*` and Lesson 17's `EnginePath.*`. `build engine` compiles `engine/engine.c` (`struct Game { u32 frame i32 hp }`) to `out/engine/engine_<N>.dll` and writes its path to `out/engine/current.txt`, and `build host` makes an `out/devenv` that ticks it three times. Run every command from the repository root: on Windows in the x64 Native Tools Command Prompt, on macOS or Linux in any terminal with `cc`. The lessons assume a 64-bit build.

## Where this fits

Lesson 14 migrated `hp` between two **separate** blocks: each `engine_instance_open` reserved its own 32 GB, and `migrate_block` copied from one block into the other. [Lesson 17 §6](17-builder-tutorial.md#6.%20%60build%20engine%60) made `build engine` compile a uniquely named engine DLL, exit `0`, and only then write its path to `out/engine/current.txt` (the `ENGINE_CURRENT` macro); a failed build exits `1` and leaves `current.txt` alone. This lesson joins them into the reload a running host performs, **in one block that never moves**:

![One reload: build, snapshot V1, open V2 beside V1, place V2 in V1's block, plan and copy from the snapshot, swap. Failures in the first three steps leave the block untouched; failures in the last three copy the snapshot back. Either way V2 unloads and V1 stays current.](diagrams/18-reload-pipeline.svg)

**Predict:** step 4 lets V2's `engine_init` overwrite V1's block *before* the plan exists. Why is that safe? (Step 2 already copied every byte V1 owns into the reload arena. Every later failure copies them back, and step 5 copies from that copy.)

What's real and what's faked:

- **Change detection is not tested here.** `devenv` owns it, with Lesson 04's `watch_snapshot` and `should_rebuild`, which are already tested. The pipeline starts at "a change was reported".
- **The build is injected.** `reload_engine` takes a `BuildFn`. The tests pass a fake that writes a prebuilt fixture's path, so the default suite never runs a compiler. §10 writes the real one, and one integration test you run on purpose uses it.
- **One shot before a loop.** Following the project rule in `AGENTS.md`, the whole pipeline is proven by tests that call it once (§3, §9). Only then does §11 put it in `devenv`'s loop.

**How every checkpoint works.** Every function with logic in it is public and gets its own tests: write a test, add a stub so it compiles, watch an assertion fail, pass it with the simplest code, then write the next test that breaks the shortcut. When a test passes on its first run, you break the code on purpose to prove the test can fail. Work goes **outside in**: §3 writes the whole-pipeline test first and parks it; §4 to §8 build each step; §9 comes back to it. Red outputs below show clang's form; MSVC's C compiler prints only `Failure (Expected == Actual)` with the file and line ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)), and the `*_MSG` assertions print their message on both.

Every file the lesson touches:

| File | What it holds | Compiled into |
| --- | --- | --- |
| `memorymigration/memory/reload.h/.c` (new) | the pipeline steps, `reload_engine`, `build_engine` | the test program; `out/devenv` |
| `memorymigration/memory_test/reload_test.c` (new) | the tests | the test program |
| `memorymigration/memory_test/dll_test.h` (new), `dll_test.c` | Lesson 14's probe helpers, shared with `reload_test.c` | the test program |
| `memorymigration/memory/builder.c` | two new test sources and two new headers (§2.4); three more host sources (§11) | `build.exe` |
| `devenv.c` (repository root) | Lesson 17's host, its loop rewritten in §11 | `out/devenv` (Windows `out\devenv.exe`), by `build host` |

Nothing in the fixture DLLs changes. Every test uses Lesson 14's fixtures exactly as `build` already compiles them.

## 1. Give each allocation the lifetime of its reload

[Lesson 03](03-lifetimes-tutorial.md#1.%20Group%20allocations%20by%20when%20they%20die) sorted allocations by when they die and named a reload lifetime: "V1's layout snapshot and copied state bytes". Now that the reload exists, here is everything it allocates, and one lifetime Lesson 03's table didn't need yet:

| Lifetime | Dies when | What lives there | Where |
| --- | --- | --- | --- |
| Process | `devenv` exits | the 32 GB engine reservation and the block in it | `EngineInstance.pages` (Lesson 14) |
| Module | the next successful swap | the current module's layout, `current.layout` | a **layout arena**, reset when V2 becomes current |
| Reload | the next reload starts | V1's layout copy, V1's state bytes copy, V2's layout | a **reload arena**, reset at the start of every reload |

Why each item is a reload-lifetime item, and why none may outlive it:

- **V1's layout copy.** The swap resets the layout arena, which is where `current.layout` lives. The planner still needs V1's description after that, so the reload copies it first. Nothing reads it after the reload ends.
- **V1's state bytes copy.** V2's `engine_init` rewrites the block in place. Until the reload has succeeded or rolled back, this copy is the only record of V1's state; afterwards it's either migrated or copied back, and dead either way.
- **V2's layout.** `capture_layout` needs an arena while V2 is still on trial. If V2 becomes current, the swap copies its layout into the layout arena, because the **next** reload resets this one and then reads `current.layout`: a `current.layout` left in the reload arena would be the exact bug from [Lesson 03 §3.3](03-lifetimes-tutorial.md#3.3%20The%20classic%20bug%3A%20a%20pointer%20that%20outlives%20its%20frame), a pointer kept across a reset.
- **The copy plan.** It never reaches the reload arena: `migrate_block` (Lesson 14) builds it in a 64-operation array on its own stack and throws it away when it returns. When you remove that shortcut, size the array from the two layouts and carve it from the reload arena; the lifetime is the same.

Resetting at the **start** of a reload rather than the end keeps the last reload's scratch inspectable in a debugger until the next save, and it means a reload that returned early can never leave the arena dirty for the next one.

## 2. Create the files

### 2.1 Share Lesson 14's probe helpers

`reload_test.c` needs `HoldImage`, `ImageWasReleased`, `ReadValues`, and `FIXTURE`, which are `static` in `dll_test.c`. Move their declarations into a header both test files include. Create `memorymigration/memory_test/dll_test.h`:

```c file:memorymigration/memory_test/dll_test.h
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

Then open `memorymigration/memory_test/dll_test.c`:

1. Replace `#include "engine_host.h"` with `#include "dll_test.h"`.
2. Delete the `#ifdef _WIN32` block that defines `FIXTURE`; it lives in the header now.
3. Remove `static` from the definitions of `HoldImage`, `ImageWasReleased`, and `ReadValues`. Keep their bodies, `TouchFn`, and `ReadFn` as they are.

```c file:memorymigration/memory_test/dll_test.c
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
// ... existing WriteCurrent and EnginePath tests from Lesson 17 ...
```

They stay helpers that return `bool`: utest's assertions only work inside a test body.

### 2.2 Declare the whole API

Create `memorymigration/memory/reload.h`. Every function the lesson builds is declared now, so the header is written once; each section below explains its function before testing it.

```c file:memorymigration/memory/reload.h
#ifndef RELOAD_H
#define RELOAD_H

#include "engine_host.h"

/* Writes the path of a freshly built engine DLL into dll_path. Tests pass a fake that never compiles. */
typedef bool (*BuildFn)(void *context, char *dll_path, size_t capacity, Error *err);

typedef struct {
    EngineLayout layout;   /* V1's layout, packed into the reload arena */
    MemoryBlock state;     /* a copy of V1's state bytes, in the reload arena */
} ReloadSnapshot;

/* Copies current's layout and state bytes into a freshly reset reload arena. */
bool reload_snapshot(const EngineInstance *current, Arena *reload_arena, ReloadSnapshot *out, Error *err);
/* Opens V2 beside V1 and checks what needs no block: ABI, exports, a nonzero state size.
   On failure V2 is unloaded again. */
bool reload_open(const char *path, EngineModule *out, uint64_t *state_size, Error *err);
/* Commits state_size bytes in V1's reservation, lets V2's init rewrite the block in place,
   and captures V2's live layout into the reload arena. Never releases pages or unloads. */
bool reload_place(EngineInstance *next, uint64_t state_size, PlatformPages *pages,
                  Arena *reload_arena, Error *err);
/* Unloads V1 and makes next current, keeping current's pages.
   On failure nothing has changed: V1 is still current and loaded. */
bool reload_swap(EngineInstance *current, EngineInstance *next, Arena *layout_arena, Error *err);
/* Snapshot, open, place, migrate, swap. On failure V1 is current with its own bytes. */
bool engine_instance_reload(EngineInstance *current, const char *path, Arena *layout_arena,
                            Arena *reload_arena, Error *err);
/* Builds, then reloads whatever the build produced. */
bool reload_engine(EngineInstance *current, BuildFn build, void *build_context,
                   Arena *layout_arena, Arena *reload_arena, Error *err);

/* The real BuildFn: context is the command line, BUILDER_EXE " engine". */
bool build_engine(void *context, char *dll_path, size_t capacity, Error *err);

#endif
```

Some choices worth a sentence each:

- **`BuildFn` takes a `void *context`.** The fake needs a fixture path, the real one a command line; one pointer carries either without the pipeline knowing which. The path comes back in a caller's buffer, not an allocation, the same contract as Lesson 17's `read_engine_path`.
- **`reload.h` doesn't include `builder.h`.** Only `reload.c` needs `ENGINE_CURRENT`, so the pipeline's header stays free of the builder's path macros. Callers that pass `BUILDER_EXE " engine"` include `builder.h` themselves.
- **V2 is an `EngineInstance` too.** `reload_open` fills `next.module`; `reload_place` fills `next.block` and `next.layout`. Its `pages` stay zero: V2 borrows V1's reservation and never owns it, so nothing about V2 can ever release it.
- **`reload_place` takes `PlatformPages *`, not an instance.** It commits through that pointer, so `current.pages.committed` grows in place. A copy of the struct would commit the OS pages and leave V1's bookkeeping behind.

Create `memorymigration/memory/reload.c` with `#include "reload.h"`, `#include "builder.h"` (for `ENGINE_CURRENT` in §10), and `#include <string.h>`, and a stub for each of the seven functions that casts every parameter to `void` and returns `false`, as earlier lessons did. For example:

```c file:memorymigration/memory/reload.c
#include "reload.h"
#include "builder.h"
#include <string.h>

bool reload_snapshot(const EngineInstance *current, Arena *reload_arena, ReloadSnapshot *out, Error *err)
{
    (void)current;
    (void)reload_arena;
    (void)out;
    (void)err;
    return false;
}

// ... the same kind of stub for the other six ...
```

### 2.3 Start the test file

Create `memorymigration/memory_test/reload_test.c` with three helpers:

```c file:memorymigration/memory_test/reload_test.c
#include "utest.h"
#include "reload.h"
#include "builder.h"
#include "dll_test.h"
#include "test_arena.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Plays build.exe engine: reports a prebuilt fixture instead of compiling. context is its path; NULL fails. */
static bool FakeBuild(void *context, char *dll_path, size_t capacity, Error *err)
{
    const char *fixture = context;
    if (fixture == NULL) {
        /* A real failed build leaves dll_path unspecified; empty keeps a mutation check safe. */
        dll_path[0] = '\0';
        SET_ERROR(err, "%s", "fake build failed");
        return false;
    }
    snprintf(dll_path, capacity, "%s", fixture);
    return true;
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

- `FakeBuild` is the `BuildFn` every test passes. It never runs a compiler, so a test reloads in about a millisecond instead of seconds.
- `SplitArenas` gives each test the two arenas from §1, carved from the shared test arena with Lesson 03's `arena_split`. 64 KB each is far more than these fixtures use. The 16-byte alignment is more than `snapshot_layout`'s `REGION_ALIGN` check needs (Lesson 14 §3.4).
- `Poison` is [Lesson 03 §4](03-lifetimes-tutorial.md#4.%20The%20shared%20test%20arena)'s `0xCD` trick, applied to one arena: anything that still points into it afterwards reads `0xCD` bytes. Tests use it to prove a copy doesn't depend on the arena it came from.

`builder.h` and `<stdlib.h>` are for §10's integration test: `BUILDER_EXE`, `ENGINE_CURRENT`, and `getenv`.

### 2.4 Add the files to the build

In `memorymigration/memory/builder.c`, add the test and the library to `TEST_SOURCES` right after `engine_host.c`, and the two headers to `TEST_HEADERS` after `engine_host.h`:

```c file:memorymigration/memory/builder.c
#define TEST_SOURCES                \
    // ... existing entries through dll_test.c ...
    LIBRARY "engine_host.c",        \
    TESTS "reload_test.c",          \
    LIBRARY "reload.c",             \
    // ... PLATFORM_SOURCE, still last ...

#define TEST_HEADERS                \
    // ... existing entries through layout_snapshot.h ...
    LIBRARY "engine_host.h",        \
    LIBRARY "reload.h",             \
    TESTS "dll_test.h",             \
    // ... existing platform.h, error.h, engine_string.h ...
```

**Checkpoint.** Run `build.exe` (or `./build`). Lesson 17's self-rebuild notices `builder.c` changed and rebuilds the builder before running the tests. Every earlier test still passes, and the new file has no tests yet. If you see `undefined symbol: _HoldImage` (clang) or `LNK2019: unresolved external symbol HoldImage` (MSVC), one of the three helpers in `dll_test.c` still says `static`.

## 3. Start outside: the whole reload in one test

Write the test that describes the goal. V1 runs, `hp` is `37`. A change is reported; the fake build "produces" `engine_v2`. After the reload, V2's own code reads `hp = 37` and `ammo = 12` from the **same** block address, and V1's image is gone.

```c file:memorymigration/memory_test/reload_test.c
// ... helpers ...

UTEST(Reload, MigratesHpIntoV2InPlace)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("engine_v1"), &probe));
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    unsigned char *const base = current.block.base;

    ASSERT_TRUE_MSG(reload_engine(&current, FakeBuild, FIXTURE("engine_v2"), &layouts, &reload, &err),
                    err.message);

    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_EQ(12, ammo);
    /* In place: the block never moved. */
    EXPECT_TRUE(current.block.base == base);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("engine_v1")));
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

`engine_instance_open` is Lesson 14's, unchanged: it reserves 32 GB, commits V1's 16 bytes, runs V1's `engine_init`, and captures V1's layout into `layouts`, the arena whose lifetime is "until the next swap". The string literal from `FIXTURE` passes as the `void *` context without a cast; in C a string literal's type is `char[]`.

Run `out/memory_test '--filter=Reload.*'` (Windows: `out\memory_test.exe --filter=Reload.*`).

> [!failure] Red
> `reload_engine` is a stub:
>
> ```text
> memorymigration/memory_test/reload_test.c:49: Failure
>   Expected : true
>     Actual : false
> [  FAILED  ] Reload.MigratesHpIntoV2InPlace
> ```

**Park it and go one level in.** Passing this honestly needs five steps that don't exist. Make the test's first statement a skip:

```c file:memorymigration/memory_test/reload_test.c
UTEST(Reload, MigratesHpIntoV2InPlace)
{
    UTEST_SKIP("parked until 9: the reload needs its steps");
    // ... keep the rest of the test ...
}
```

Every run now lists it under `[  SKIPPED ]`, so the goal stays visible without failing the build ([Lesson 13](13-c-codegen-tutorial.md) parks tests the same way). MSVC also warns `C4702: unreachable code` for the lines after the skip; that warning goes away with the skip in §9.

## 4. Snapshot V1: `reload_snapshot`

### 4.1 Copy the layout

```c file:memorymigration/memory_test/reload_test.c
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

```c file:memorymigration/memory/reload.c
bool reload_snapshot(const EngineInstance *current, Arena *reload_arena, ReloadSnapshot *out, Error *err)
{
    /* First: snapshot_layout only packs into a fresh arena. */
    return snapshot_layout(&current->layout, reload_arena, &out->layout, err);
}
```

`snapshot_layout` refuses an arena whose `used` isn't `0` (Lesson 14 §3.4), so the layout has to be the **first** thing in the reload arena. That's why the comment says "first", and why §9.5 will need the reset.

### 4.2 Copy the state bytes

```c file:memorymigration/memory_test/reload_test.c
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

```c file:memorymigration/memory/reload.c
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

```c file:memorymigration/memory_test/reload_test.c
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

**Checkpoint.** `'--filter=ReloadSnapshot.*'` reports `[  PASSED  ] 3 tests.`

## 5. Load V2 beside V1: `reload_open`

This is the green/blue part. V1's module stays loaded and stays `current`; V2's module loads next to it as a candidate. Nothing in this step writes the block, so any refusal here leaves V1 exactly as it was. Opening checks everything that needs no block: Lesson 14's ABI and layout exports through `engine_module_open`, then the two state exports, then a nonzero state size.

Both DLLs export the same names (`engine_init`, `engine_get_layout`, ...), and that's fine: Lesson 14 loads with `RTLD_LOCAL` on POSIX, Windows resolves each `GetProcAddress` inside one module, and every lookup goes through a specific `PlatformLibrary`. They do need different **file names**: loading a path that's already loaded returns the already-loaded image ([`LoadLibraryA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibrarya): "If the specified module is already loaded in the process, the function returns a handle to the module"), so V2 would *be* V1. That's why Lesson 17 numbers every engine build.

### 5.1 Open a candidate and report its state size

```c file:memorymigration/memory_test/reload_test.c
// ... ReloadSnapshot tests ...

UTEST(ReloadOpen, OpensV2BesideV1)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);

    EngineModule v2 = {0};
    uint64_t state_size = 0;
    ASSERT_TRUE_MSG(reload_open(FIXTURE("engine_v2"), &v2, &state_size, &err), err.message);
    /* 64-bit V2: an 8-byte index, two engine words, ammo, hp. */
    EXPECT_EQ((uint64_t)24, state_size);
    /* Opening V2 touched nothing V1 owns. */
    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_TRUE_MSG(engine_module_close(&v2, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

> [!failure] Red
> `out/memory_test '--filter=ReloadOpen.*'`: the stub fails the `ASSERT_TRUE_MSG` on `reload_open`.

> [!success] Green
> Open the module, find the state exports, and ask for the size:

```c file:memorymigration/memory/reload.c
bool reload_open(const char *path, EngineModule *out, uint64_t *state_size, Error *err)
{
    if (!engine_module_open(path, out, err)) {
        return false;
    }
    StateSizeFn size = (StateSizeFn)library_symbol(&out->library, "engine_state_size");
    InitFn init = (InitFn)library_symbol(&out->library, "engine_init");
    /* Checked before its test: calling a NULL export would crash, not fail an assertion. */
    if (size == NULL || init == NULL) {
        return close_after_failure(out, err, "missing state export");
    }
    *state_size = size();
    return true;
}
```

`engine_init` isn't called here, only checked: a candidate without it can't be placed, and finding that out now costs nothing. The missing-export check came before its test for the same reason as Lesson 14 §5.2's.

### 5.2 Refuse a module without state

```c file:memorymigration/memory_test/reload_test.c
// ... ReloadOpen.OpensV2BesideV1 ...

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

```c file:memorymigration/memory_test/reload_test.c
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
> Same rule as Lesson 14 §5.2: zero is not a state size. Add it after the call:

```c file:memorymigration/memory/reload.c
    *state_size = size();
    /* Zero bytes is no state at all, and committing zero bytes succeeds with nothing usable. */
    if (*state_size == 0) {
        return close_after_failure(out, err, "invalid state size");
    }
    return true;
```

### 5.4 Refuse an incompatible ABI

```c file:memorymigration/memory_test/reload_test.c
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

### 6.1 Initialize V2 in the same block

```c file:memorymigration/memory_test/reload_test.c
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

```c file:memorymigration/memory/reload.c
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

```c file:memorymigration/memory_test/reload_test.c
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

```c file:memorymigration/memory/reload.c
    next->block = (MemoryBlock){ .base = pages->base, .capacity = (size_t)state_size };
    if (!init(next->block.base, state_size, err)) {
        return false;
    }
    return capture_layout(next->module.layout_size, next->module.layout,
                          next->block.base, state_size, reload_arena, &next->layout, err);
```

`reload_place` doesn't unload V2 or restore anything when it fails. Undoing is the pipeline's job (§9), because only the pipeline holds the snapshot.

### 6.3 Refuse a state larger than the reservation

```c file:memorymigration/memory_test/reload_test.c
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

```c file:memorymigration/memory_test/reload_test.c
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

The planner's refusal works the same in place: `engine_bad` (Lesson 14's `u32 hp` candidate) makes `migrate_block` return `"layouts are incompatible"`, and §9.2 tests what the pipeline does then.

## 8. Swap: `reload_swap`

After the copy, V2 has everything. The swap makes V2 current: V1's module unloads, `current.module` and `current.block` become V2's, and V2's layout moves out of the reload arena into the layout arena. `current.pages` stays: it was always the same reservation.

### 8.1 Make V2 current

```c file:memorymigration/memory_test/reload_test.c
// ... ReloadMigrate.CopiesFromTheSnapshot ...

UTEST(ReloadSwap, MakesV2Current)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("engine_v1"), &probe));
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    const PlatformPages pages = current.pages;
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
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(12, ammo);
    EXPECT_TRUE(current.block.base == pages.base);
    EXPECT_EQ(pages.reserved, current.pages.reserved);
    ASSERT_EQ((uint32_t)1, current.layout.region_count);
    EXPECT_STREQ("Player", current.layout.regions[0].name);
    EXPECT_EQ((uint64_t)16, current.layout.regions[0].offset);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("engine_v1")));
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

The test skips the migration on purpose: the swap doesn't care what's in the block. At the end, `engine_instance_close(&current)` is right: `current` owns the pages, and now owns V2's module.

> [!failure] Red
> `out/memory_test '--filter=ReloadSwap.*'`: the stub fails the `ASSERT_TRUE_MSG` on `reload_swap`.

> [!success] Green
> Unload V1, give the layout arena V2's layout, then move V2's module and block into `current`:

```c file:memorymigration/memory/reload.c
bool reload_swap(EngineInstance *current, EngineInstance *next, Arena *layout_arena, Error *err)
{
    if (!engine_module_close(&current->module, err)) {
        return false;
    }
    /* V1's layout dies with V1. V2's lives in the reload arena, which the next reload resets. */
    arena_reset(layout_arena);
    if (!snapshot_layout(&next->layout, layout_arena, &current->layout, err)) {
        return false;
    }
    current->module = next->module;
    current->block = next->block;
    return true;
}
```

Unloading V1 first is deliberate. It's the one step here the OS can refuse, and if it does, nothing has changed yet: V1 is still loaded, so the pipeline can still roll back to it. `arena_reset` then makes the layout arena fresh, which `snapshot_layout` requires. Copying `next->module` by value is safe because `next` is a local of the pipeline that's never used again.

### 8.2 Keep V1 when V2's layout won't fit

```c file:memorymigration/memory_test/reload_test.c
// ... ReloadSwap.MakesV2Current ...

UTEST(ReloadSwap, KeepsV1WhenTheLayoutArenaIsTooSmall)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    EngineInstance next = {0};
    uint64_t state_size = 0;
    ASSERT_TRUE_MSG(reload_open(FIXTURE("engine_v2"), &next.module, &state_size, &err), err.message);
    ASSERT_TRUE_MSG(reload_place(&next, state_size, &current.pages, &reload, &err), err.message);
    /* Far too small for V2's layout copy. */
    Arena tiny;
    ASSERT_TRUE(arena_split(&reload, 8, 16, &tiny));

    EXPECT_FALSE(reload_swap(&current, &next, &tiny, &err));
    EXPECT_STREQ("layout arena too small", err.message);
    EXPECT_TRUE(current.module.is_open);
    EXPECT_EQ((uint64_t)12, current.layout.regions[0].offset);
    EXPECT_TRUE_MSG(engine_module_close(&next.module, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

> [!failure] Red
> The message already matches, because `snapshot_layout` reports the same words, but `EXPECT_TRUE(current.module.is_open)` fails: V1 was unloaded before the copy was refused. That's the one failure mode a swap must not have. There'd be no V1 to fall back to, and `current.module` would point at an unloaded image.

> [!success] Green
> Measure first, with Lesson 14's `snapshot_size`, before changing anything:

```c file:memorymigration/memory/reload.c
bool reload_swap(EngineInstance *current, EngineInstance *next, Arena *layout_arena, Error *err)
{
    /* Measured before anything changes, so this is the only refusal that leaves V1 loaded. */
    if (snapshot_size(&next->layout) > layout_arena->capacity) {
        return layout_error(err, "layout arena too small");
    }
    if (!engine_module_close(&current->module, err)) {
        return false;
    }
    /* V1's layout dies with V1. V2's lives in the reload arena, which the next reload resets. */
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
> `out/memory_test '--filter=Reload.*'`: `reload_engine` is still a stub, and the `ASSERT_TRUE_MSG` on it fails.

> [!success] Green
> Chain the steps, happy path only for now: any failure just returns.

```c file:memorymigration/memory/reload.c
bool engine_instance_reload(EngineInstance *current, const char *path, Arena *layout_arena,
                            Arena *reload_arena, Error *err)
{
    ReloadSnapshot snapshot = {0};
    if (!reload_snapshot(current, reload_arena, &snapshot, err)) {
        return false;
    }
    EngineInstance next = {0};
    uint64_t state_size = 0;
    if (!reload_open(path, &next.module, &state_size, err)) {
        return false;
    }
    if (!reload_place(&next, state_size, &current->pages, reload_arena, err) ||
        !migrate_block(&snapshot.layout, &snapshot.state, &next.layout, &next.block, err) ||
        !reload_swap(current, &next, layout_arena, err)) {
        return false;
    }
    return true;
}

bool reload_engine(EngineInstance *current, BuildFn build, void *build_context,
                   Arena *layout_arena, Arena *reload_arena, Error *err)
{
    /* The same capacity as PlatformLibrary.name, which load_library copies the path into. */
    char dll_path[256];
    if (!build(build_context, dll_path, sizeof(dll_path), err)) {
        return false;
    }
    return engine_instance_reload(current, dll_path, layout_arena, reload_arena, err);
}
```

`engine_instance_reload` is the contract's "reload from this path"; `reload_engine` adds the build in front. The path lives on the stack because it's only needed until `load_library` has copied it.

Rerun `'--filter=Reload.*'`: `[  PASSED  ] 1 tests.` V2's own code reads `hp = 37` and `ammo = 12`, the block's base address never changed, and V1's image is gone. Run plain `build.exe` too: nothing else broke.

The happy path works. The next four tests are about the other path. Look at the `return false` inside the `||` chain: by then V2's `init` may have rewritten the block, and nothing puts V1's bytes back.

### 9.2 Restore V1 when the plan is refused

```c file:memorymigration/memory_test/reload_test.c
// ... ReloadSwap tests ...

UTEST(Reload, RestoresV1WhenThePlanIsRefused)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);

    EXPECT_FALSE(engine_instance_reload(&current, FIXTURE("engine_bad"), &layouts, &reload, &err));
    EXPECT_STREQ("layouts are incompatible", err.message);

    /* V1's own code, reading through V1's own index. */
    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

**Predict:** V1 is still current and loaded, and the plan was refused before any field was copied. What does V1 read for `hp`?

> [!failure] Red
> ```text
>   Expected : (37) == (hp)
>     Actual : 37 vs 12
> ```
>
> `engine_bad`'s `init` rewrote the whole block, **including the index**: V1's `player_offset` now says `16`, V2's value. V1's code trusts its index, reads 4 bytes at `0x10`, and finds `engine_bad`'s `ammo = 12`. V1 is "untouched" as a module and broken as state.

> [!success] Green
> On every failure after `reload_open`, copy the snapshot's bytes back over the block:

```c file:memorymigration/memory/reload.c
    /* From here on the block may hold V2's bytes: every failure restores V1's. */
    if (!reload_place(&next, state_size, &current->pages, reload_arena, err) ||
        !migrate_block(&snapshot.layout, &snapshot.state, &next.layout, &next.block, err) ||
        !reload_swap(current, &next, layout_arena, err)) {
        memcpy(current->block.base, snapshot.state.base, snapshot.state.capacity);
        return false;
    }
```

The restore writes V1's 16 bytes. Anything V2 wrote past them stays in the committed pages and is never read: V1's block is still 16 bytes. The commit also stays, since a commit never shrinks (Lesson 01); the next reload reuses it. When the restore runs after `reload_place` failed at `commit_pages`, the block was never touched, and copying the same bytes back is harmless.

### 9.3 Unload V2 when it fails

```c file:memorymigration/memory_test/reload_test.c
// ... Reload.RestoresV1WhenThePlanIsRefused ...

UTEST(Reload, UnloadsV2WhenItsInitFails)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("init_fails"), &probe));
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);

    EXPECT_FALSE(engine_instance_reload(&current, FIXTURE("init_fails"), &layouts, &reload, &err));
    EXPECT_STREQ("fixture init failed", err.message);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("init_fails")));
    EXPECT_TRUE(current.module.is_open);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

> [!failure] Red
> `EXPECT_TRUE(ImageWasReleased(...))` fails: the rejected candidate is still mapped. Every refused save in a long `devenv` session would leak one module.

> [!success] Green
> After the restore, close V2's module, with a separate `Error` so the close can't overwrite the reason the reload failed:

```c file:memorymigration/memory/reload.c
        memcpy(current->block.base, snapshot.state.base, snapshot.state.capacity);
        Error close_err;
        /* err already says what failed; a second error here would only hide it. */
        engine_module_close(&next.module, &close_err);
        return false;
```

When `reload_swap` failed after unloading V1... it can't: §8.2 made the size check its only refusal after which anything changed, and it comes before the unload. When `reload_swap` fails at V1's unload, V1 is still loaded and V2 gets closed here, which is right.

### 9.4 Keep V1 when the build fails

```c file:memorymigration/memory_test/reload_test.c
// ... Reload.UnloadsV2WhenItsInitFails ...

UTEST(Reload, KeepsV1WhenTheBuildFails)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);

    EXPECT_FALSE(reload_engine(&current, FakeBuild, NULL, &layouts, &reload, &err));
    EXPECT_STREQ("fake build failed", err.message);
    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

A compile error in `engine.c` is the most common failed reload you'll see. It passes: `reload_engine` already stops on `false`. Mutation check: replace the `if (!build(...)) { return false; }` block with a bare `build(build_context, dll_path, sizeof(dll_path), err);`. The pipeline then tries to load the empty path `FakeBuild` left behind and reports `load_library`'s message instead (on macOS: ``load_library: dlopen("") failed: ...``), so `EXPECT_STREQ` fails. Restore it. This is why `FakeBuild` writes an empty string on failure: the mutation stays a clean assertion instead of reading an uninitialized buffer.

### 9.5 Reset the reload arena every reload

So far every test reloaded once, from a freshly split arena. A running host reloads again and again with the same one.

```c file:memorymigration/memory_test/reload_test.c
// ... Reload.KeepsV1WhenTheBuildFails ...

UTEST(Reload, ResetsTheReloadArenaEveryReload)
{
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    EngineInstance current = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), &layouts, &current, &err), err.message);
    ASSERT_TRUE_MSG(engine_instance_reload(&current, FIXTURE("engine_v2"), &layouts, &reload, &err),
                    err.message);
    /* Play a little in V2, through the layout, so only migration can carry 99 back. */
    const FieldLayout *hp_field = find_field(&current.layout.regions[0], "hp");
    ASSERT_TRUE(hp_field != NULL);
    const int32_t played = 99;
    memcpy(current.block.base + current.layout.regions[0].offset + hp_field->offset, &played,
           sizeof(played));

    ASSERT_TRUE_MSG(engine_instance_reload(&current, FIXTURE("engine_v1"), &layouts, &reload, &err),
                    err.message);

    int32_t hp = 0;
    int32_t ammo = -1;
    EXPECT_TRUE(ReadValues(&current, &hp, &ammo));
    EXPECT_EQ(99, hp);
    EXPECT_EQ(0, ammo);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

V1 → V2 → V1. The second reload goes **backwards**: V2's `ammo` has nowhere to go in V1, and a removed field isn't an error (Lesson 07 §2.4). V1's `init` sets `hp = 37` by itself, so the test writes `99` first, through the layout and Lesson 07's `find_field`, the same way the migrator addresses fields. Only a real migration brings `99` back.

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

```c file:memorymigration/memory/reload.c
bool engine_instance_reload(EngineInstance *current, const char *path, Arena *layout_arena,
                            Arena *reload_arena, Error *err)
{
    /* The last reload's snapshot and V2 layout are dead: nothing outside a reload points here. */
    arena_reset(reload_arena);
    // ... existing snapshot, open, place, migrate, swap, and the failure path ...
}
```

The reset is safe for exactly the reason §8 copies V2's layout out: after a swap, `current.layout` lives in the layout arena, so nothing that outlives a reload points into the reload arena. Try the other order as a check: comment out the `snapshot_layout` copy in `reload_swap` and set `current->layout = next->layout;` instead. `ReloadSwap.MakesV2Current` fails at `EXPECT_STREQ("Player", ...)` after `Poison` (on clang: `Actual : "ÍÍÍÍ..."` or similar `0xCD` bytes). Restore it.

**Checkpoint.** `'--filter=Reload.*'` reports `[  PASSED  ] 5 tests.` Run plain `build.exe`: the whole suite passes, with no `[  SKIPPED ]` line yet.

> [!tip] Optional refactor: `engine_instance_open` is `reserve` plus two steps
> `reload_open` repeats the checks inside Lesson 14's `engine_instance_open`, and `reload_place` repeats its commit, `init`, and capture. With the suite green, you can say so in code. Replace the body of `engine_instance_open` in `engine_host.c`, and add `#include "reload.h"` after `#include "engine_host.h"` there:
>
> ```c file:memorymigration/memory/engine_host.c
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
> Lesson 14's seven `EngineInstance.*` tests are the safety net; rerun them, then the whole suite. Opening and reloading are now visibly the same steps, minus the reservation and plus the snapshot, migrate, and swap. The cost is a dependency: anything that compiles `engine_host.c` must now compile `reload.c` too. The test program already does, and §11 adds it to `HOST_SOURCES`.

## 10. The real build step

The pipeline is proven with a fake. The real `BuildFn` runs Lesson 17's builder and reads the path it published. Every piece it needs exists already:

- **`BUILDER_EXE " engine"`** is the command: `build.exe engine` on Windows, `./build engine` on POSIX. The `./` matters there: `run_process` hands the line to `sh`, which looks up a bare `build` on `PATH`, not in the current directory. The two literals join into one string, so the command needs no formatting.
- **Exit status** is [Lesson 17 §6](17-builder-tutorial.md#6.%20%60build%20engine%60)'s contract: `0` means a new DLL exists and `current.txt` names it; `1` means it doesn't, and `current.txt` still names the last good build. The builder may print `build: rebuilding myself` first and rerun itself; that's still one process from the caller's side.
- **`read_engine_path(S(ENGINE_CURRENT), ...)`** from `engine_host.h` ([Lesson 17 §7.1](17-builder-tutorial.md#7.1%20%60read_engine_path%60%3A%20the%20host's%20side%20of%20%60current.txt%60)) reads that path into a buffer, terminated for `load_library`, and refuses one that doesn't fit.

### 10.1 `build_engine`: run the builder, then read its answer

```c file:memorymigration/memory/reload.c
bool build_engine(void *context, char *dll_path, size_t capacity, Error *err)
{
    const char *command = context;
    int exit_code = 0;
    if (!run_process(String_cstr(command), &exit_code, err)) {
        return false;
    }
    if (exit_code != 0) {
        SET_ERROR(err, "%s failed (exit code %d)", command, exit_code);
        return false;
    }
    /* build engine writes this only after the DLL compiled, so it names a complete file. */
    return read_engine_path(S(ENGINE_CURRENT), dll_path, capacity, err);
}
```

It has no unit test. Each decision in it is tested elsewhere (`run_process` in Lesson 01, the exit-code contract and `read_engine_path` in Lesson 17), and testing what's left would mean faking a process to check four lines. Reading `current.txt` only after `build engine` exits `0` is what makes Lesson 17's plain overwrite safe enough: the file is never read while the builder is writing it. After a failed build, `build_engine` never reads it, so the pipeline never sees the stale path; `reload_engine` stops at the `false` (§9.4's test).

### 10.2 One integration test, run on purpose

The fake proves the pipeline; this test proves the real build plugs into it. Add it at the end of `reload_test.c`:

```c file:memorymigration/memory_test/reload_test.c
// ... Reload tests ...

UTEST(ReloadIntegration, RebuildsTheRealEngine)
{
#ifdef _MSC_VER
/* MSVC deprecates getenv for _dupenv_s (C4996); standard C has only getenv. */
#pragma warning(suppress : 4996)
#endif
    const char *enabled = getenv("ENGINE_INTEGRATION");
    if (enabled == NULL) {
        UTEST_SKIP("set ENGINE_INTEGRATION=1 to run: it compiles the engine");
    }
    Arena layouts;
    Arena reload;
    ASSERT_TRUE(SplitArenas(test_arena_reset(), &layouts, &reload));
    Error err = {0};
    char v1_path[256];
    ASSERT_TRUE_MSG(read_engine_path(S(ENGINE_CURRENT), v1_path, sizeof(v1_path), &err), err.message);
    EngineInstance current = {0};
    ASSERT_TRUE_MSG(engine_instance_open(v1_path, &layouts, &current, &err), err.message);
    unsigned char *const base = current.block.base;

    ASSERT_TRUE_MSG(reload_engine(&current, build_engine, BUILDER_EXE " engine", &layouts, &reload, &err),
                    err.message);

    /* build engine names every DLL it compiles differently. */
    EXPECT_STRNE(v1_path, current.module.library.name);
    EXPECT_TRUE(current.block.base == base);
    EXPECT_TRUE_MSG(engine_instance_close(&current, &err), err.message);
}
```

It isn't in the default suite, because the default suite is what `build` and `build watch` run on every save:

- **It needs a compiler and takes a while.** It runs `build engine`: generate, compile, link. That's a quarter of a second on macOS in verification and more with MSVC, on every save, for a check whose answer only changes when Lesson 17's code does.
- **It would run the builder from inside the builder.** `build` runs the tests; this test would run `build engine`, which may decide to rebuild itself by renaming the running `build.exe` ([Lesson 17 §4](17-builder-tutorial.md#4.%20The%20rename%2C%20rebuild%2C%20rerun%20dance)), while the outer `build.exe` is still waiting for the tests.
- **It depends on the checkout, not on fixtures.** It reads whatever `out/engine/current.txt` says, so its result depends on what you built last.

[`UTEST_SKIP`](https://github.com/sheredom/utest.h) reports it as skipped, so it stays visible in every run and doesn't fail the build. `getenv` is standard C ([C99 §7.20.4.5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)); MSVC flags it with [C4996](https://learn.microsoft.com/en-us/cpp/error-messages/compiler-warnings/compiler-warning-level-3-c4996), and [`#pragma warning(suppress)`](https://learn.microsoft.com/en-us/cpp/preprocessor/warning) silences that warning for the next line only. Clang never sees the pragma.

**Checkpoint.** Build the engine once so `current.txt` names a DLL built from the current sources, then run the test with the variable set:

```text
build.exe engine
set ENGINE_INTEGRATION=1
out\memory_test.exe --filter=ReloadIntegration.*
set ENGINE_INTEGRATION=
```

```sh
./build engine
ENGINE_INTEGRATION=1 out/memory_test '--filter=ReloadIntegration.*'
```

> [!success] Green
> Observed on macOS:
>
> ```text
> [ RUN      ] ReloadIntegration.RebuildsTheRealEngine
> build: engine out/engine/engine_1.so
> [       OK ] ReloadIntegration.RebuildsTheRealEngine (261098583ns)
> [  PASSED  ] 1 tests.
> ```
>
> The middle line is the builder's own output. On Windows, `cl` and `link` print a few lines before it (`engine.c`, `Creating library out\engine\engine_1.lib ...`). A plain `build.exe` run still shows `[  SKIPPED ] ReloadIntegration.RebuildsTheRealEngine`.

Common failures:

- **`layouts are incompatible`**: `current.txt` named a DLL built from different sources than the ones on disk, for example after a refused reload in `devenv` (§11). Run `build engine` once more, then the test.
- **`./build engine failed (exit code 1)`**: the engine didn't compile. Run the command yourself and read the compiler's error.
- **`./build engine failed (exit code 127)`** on POSIX: `sh` didn't find the builder. Run the test from the repository root, where `./build` is.

## 11. The host loop: `devenv`

Everything the loop decides is tested: `should_rebuild` decides when, `first_changed` names the file, `watch_snapshot` reads the disk (Lesson 04), and `reload_engine` does the rest (this lesson). What's left is sleeping, printing, and calling the engine once a frame. Like Lesson 04's watch loop, it has no unit test; testing it would mean faking time, files, and a compiler to check thirty lines of glue. The manual checkpoint below runs it for real.

### 11.1 Rewrite `devenv.c`

[Lesson 17 §7.2](17-builder-tutorial.md#7.2%20%60devenv.c%60)'s `devenv.c` opens the engine `current.txt` names, ticks it three times, and exits. Keep its startup and turn the three ticks into a loop that sleeps, polls `engine/`, and reloads. Replace the file:

```c file:devenv.c
#include "memorymigration/memory/engine_host.h"
#include "memorymigration/memory/builder.h"
#include "memorymigration/memory/reload.h"

#include <stdio.h>
#include <string.h>

/* One frame at about 60 updates a second. */
#define FRAME_MS 16
/* Check the sources every 15 frames, about four times a second, like build watch. */
#define POLL_FRAMES 15
/* Print the frame count about once a second. */
#define PRINT_FRAMES 60

typedef uint32_t (ENGINE_CALL *UpdateFn)(void *state);

#ifdef _WIN32
#define ENGINE_SOURCE_DIR "engine\\"
#else
#define ENGINE_SOURCE_DIR "engine/"
#endif

/* A change to any of these means: build the engine again and reload it. */
static const char *const engine_files[] = {
    ENGINE_SOURCE_DIR "engine.c",
    ENGINE_SOURCE_DIR "engine.mem",
};
#define ENGINE_FILE_COUNT (sizeof(engine_files) / sizeof(engine_files[0]))

static UpdateFn find_update(EngineInstance *engine)
{
    return (UpdateFn)library_symbol(&engine->module.library, "engine_update");
}

int main(void)
{
    Error err = {0};
    char dll_path[256];
    if (!read_engine_path(S(ENGINE_CURRENT), dll_path, sizeof(dll_path), &err)) {
        printf("devenv: %s (run build engine first)\n", err.message);
        return 1;
    }

    PlatformPages pages = {0};
    /* shortcut: an 8 MB reload arena caps the engine's state at a little under 8 MB; grow it with the state. */
    size_t bytes = 16u << 20;
    if (!reserve_pages(bytes, &pages, &err) || !commit_pages(&pages, bytes, &err)) {
        printf("devenv: %s\n", err.message);
        return 1;
    }
    Arena arena;
    arena_init(&arena, pages.base, pages.committed);
    Arena layouts;
    Arena reload;
    if (!arena_split(&arena, 64u << 10, 16, &layouts) || !arena_split(&arena, 8u << 20, 16, &reload)) {
        printf("devenv: the host arena is too small\n");
        return 1;
    }

    EngineInstance engine = {0};
    if (!engine_instance_open(dll_path, &layouts, &engine, &err)) {
        printf("devenv: %s: %s\n", dll_path, err.message);
        return 1;
    }
    UpdateFn update = find_update(&engine);
    if (update == NULL) {
        printf("devenv: %s has no engine_update\n", dll_path);
        return 1;
    }

    FileTimeStamp built[ENGINE_FILE_COUNT];
    FileTimeStamp previous[ENGINE_FILE_COUNT];
    FileTimeStamp current[ENGINE_FILE_COUNT];
    /* Missing at startup means a typo in the list, not an editor mid-save: stop. */
    if (!watch_snapshot(engine_files, ENGINE_FILE_COUNT, built, &err)) {
        printf("devenv: %s\n", err.message);
        return 1;
    }
    memcpy(previous, built, sizeof(built));
    printf("devenv: running %s, watching %u files, Ctrl+C to stop\n", dll_path, (unsigned)ENGINE_FILE_COUNT);

    bool waiting = false;
    for (uint64_t tick = 1;; tick += 1) {
        if (tick % POLL_FRAMES == 0) {
            if (!watch_snapshot(engine_files, ENGINE_FILE_COUNT, current, &err)) {
                /* Usually an editor between removing and renaming a file; say so once. */
                if (!waiting) {
                    printf("devenv: waiting for %s\n", err.message);
                    waiting = true;
                }
            } else {
                waiting = false;
                if (should_rebuild(built, previous, current, ENGINE_FILE_COUNT)) {
                    size_t changed = first_changed(built, current, ENGINE_FILE_COUNT);
                    printf("devenv: %s changed, reloading\n", engine_files[changed]);
                    /* Record what this build saw: a refused reload waits for the next save. */
                    memcpy(built, current, sizeof(built));
                    if (reload_engine(&engine, build_engine, BUILDER_EXE " engine", &layouts, &reload, &err)) {
                        printf("devenv: reloaded %s\n", engine.module.library.name);
                    } else {
                        printf("devenv: kept %s: %s\n", engine.module.library.name, err.message);
                    }
                    /* The current module may have changed: never call through the old one's pointer. */
                    update = find_update(&engine);
                    if (update == NULL) {
                        printf("devenv: %s has no engine_update\n", engine.module.library.name);
                        return 1;
                    }
                }
                memcpy(previous, current, sizeof(previous));
            }
        }
        uint32_t frame = update(engine.block.base);
        if (frame % PRINT_FRAMES == 0) {
            printf("devenv: frame %u\n", (unsigned)frame);
        }
        /* When stdout is a pipe or file it is fully buffered; show this frame's output now. */
        fflush(stdout);
        sleep_ms(FRAME_MS);
    }
}
```

What changed from Lesson 17's version, and why:

- **Two arenas instead of one.** Lesson 17's 64 KB arena held the layout snapshot for the life of the process. Now there are §1's two lifetimes: `layouts` for the current module's layout, `reload` for one reload's scratch, both split from one 16 MB host reservation. The engine's block is still its own 32 GB reservation, made once by `engine_instance_open`; every reload commits inside it, and `engine.block.base` never changes for the life of the process.
- **The loop is Lesson 04's, with a frame in it.** Same `built`/`previous`/`current` arrays, same settle rule, same "say so once" for a file missing mid-save. The difference is that the engine runs between polls: 15 frames of `engine_update`, then one poll.
- **The host still never reads `frame`.** It prints what `engine_update` returns, every 60th frame, so a reload that loses the count shows up as the numbers starting over.
- **The reload runs inside a frame.** While `build engine` compiles, the engine doesn't update: the frame stalls for the length of a compile, then continues with the migrated state. Moving the build to a background thread is a later lesson's job.
- **`update` is looked up again after every reload attempt.** After a swap, the old pointer points into an unloaded image; calling it would jump into unmapped code. After a refused reload, the lookup returns the same function.
- **A refused reload prints and keeps running.** `built` already records the refused save, so the loop waits for your next one instead of rebuilding in a circle.
- **No `engine_instance_close` at the end.** The loop only ends with Ctrl+C, and the OS unmaps everything when the process exits.
- **`ENGINE_SOURCE_DIR`** is local because `SLASH` is private to `builder.c`. The watched paths use each platform's separator, like `ENGINE_DIR` in `builder.h`.

### 11.2 Add the new sources to `build host`

`devenv.c` now calls `watch_snapshot`, `should_rebuild`, and `first_changed` (in `builder.c`), `reload_engine` and `build_engine` (in `reload.c`), and, through the pipeline, `migrate_block` and the `build_copy_plan` it calls (in `memory.c`). [Lesson 17 §7.3](17-builder-tutorial.md#7.3%20%60host_compile_command%60%20and%20%60build%20host%60)'s `HOST_SOURCES` doesn't compile any of them yet. Append them, before `PLATFORM_SOURCE`:

```c file:memorymigration/memory/builder.c
#define HOST_SOURCES                \
    "devenv.c",                     \
    LIBRARY "engine_host.c",        \
    LIBRARY "layout_snapshot.c",    \
    LIBRARY "arena.c",              \
    LIBRARY "builder.c",            \
    LIBRARY "reload.c",             \
    LIBRARY "memory.c",             \
    PLATFORM_SOURCE
```

`builder.c` brings its own compile-command arrays into `devenv` with it; they're a few hundred bytes of string pointers nothing in the host reads. Then build both, from the repository root:

```text
build.exe engine
build.exe host
```

POSIX: `./build engine`, `./build host`. Saving `builder.c` makes the next `build.exe` rebuild itself first (`build: rebuilding myself`), as in Lesson 17. The host builds with `/W4` (or `-Wall -Wextra -pedantic`) and no warnings.

If the link fails with an undefined `watch_snapshot`, `reload_engine`, or `migrate_block` (MSVC: `LNK2019: unresolved external symbol`), one of the three lines is missing.

### 11.3 Checkpoint: keep the frame count alive across a schema change

1. Start the host in its own terminal: `out\devenv.exe` (POSIX: `out/devenv`). It prints `devenv: running out\engine\engine_N.dll, watching 2 files, Ctrl+C to stop`, then a `frame` line about once a second.
2. **Add a field** in front of `frame` in `engine/engine.mem` and save:

   ```text file:engine/engine.mem
   struct Game {
       i32 lives
       u32 frame
       i32 hp
   }
   ```

   `frame` moves from offset 0 to offset 4, and `hp` from 4 to 8. That's the in-place copy from §7: V2's `init` zeroes the block, and the plan copies `frame` and `hp` by name from the snapshot to their new offsets. `lives` is new, so it keeps V2's default.
3. **Make an incompatible change**: change `u32 frame` to `i32 frame` and save. The engine still compiles; the plan refuses the kind change.
4. Change it back to `u32`, save, and watch it reload again. Stop with Ctrl+C.

> [!success] Green
> Observed on macOS, saving at step 2 and step 3:
>
> ```text
> devenv: running out/engine/engine_2.so, watching 2 files, Ctrl+C to stop
> devenv: frame 60
> devenv: frame 120
> devenv: engine/engine.mem changed, reloading
> build: engine out/engine/engine_3.so
> devenv: reloaded out/engine/engine_3.so
> devenv: frame 180
> devenv: frame 240
> devenv: frame 300
> devenv: engine/engine.mem changed, reloading
> build: engine out/engine/engine_4.so
> devenv: kept out/engine/engine_3.so: layouts are incompatible
> devenv: frame 360
> devenv: frame 420
> ```
>
> After the first reload the count continues at 180, not 60: V2's `init` set `frame` to `0`, and the migration copied the old value over it. After the second, the build succeeded but the reload was refused, and V1 (here `engine_3`) kept counting. The `build:` lines are the builder's own output, from the child process `run_process` started.

On Windows the same run reloaded `engine_1.dll` → `engine_2.dll` and refused `engine_3.dll`, with `cl`'s file names and `link`'s `Creating library ...` lines between the `devenv:` lines. The count climbs more slowly there: [`Sleep`](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-sleep) rounds to the system timer's resolution, so 16 ms is often closer to 31. A new file name per build is what lets `engine_2.dll` load while `engine_1.dll` is still loaded: Windows won't let the linker overwrite a DLL a process has loaded ([Lesson 17 §6](17-builder-tutorial.md#6.%20%60build%20engine%60)).

**Predict, then check.** After step 3, quit `devenv` and start it again without saving anything. What does it run, and with what count? (It loads `engine_4`, the refused `i32 frame` build, because `current.txt` names the newest **successful build**, not the running module. Its count starts from `0`: state lives in the host's pages, and a new process has new pages.)

Common failures:

- **`devenv: ... (run build engine first)`**: there's no `out/engine/current.txt` yet. Run `build engine`.
- **`LNK1104: cannot open file 'out\devenv.exe'`** from `build host`: `devenv` is still running, and Windows won't let the linker replace a running executable (the same as `out\memory_test.exe` in Lesson 04). Stop it with Ctrl+C first.
- **Don't stop it with `taskkill /im devenv.exe`.** Visual Studio's IDE is also called [`devenv.exe`](https://learn.microsoft.com/en-us/visualstudio/ide/reference/devenv-command-line-switches), and `/im` matches every process with that name. Use Ctrl+C in its terminal, or Task Manager's path column to pick the right one.
- **Nothing happens after a save**: the file isn't `engine/engine.c` or `engine/engine.mem`. Add it to `engine_files` and rebuild the host.
- **`devenv: kept ...: build.exe engine failed (exit code 1)`**: the engine didn't compile; the builder's error is printed just above. Fix it and save again; V1 kept running meanwhile.
- **`out/engine/` fills up with `engine_N` files.** Every build keeps its DLL, because a running host may still have it loaded. Delete old ones while `devenv` isn't running.

## What you proved

- **A reload is six public, test-driven steps**: build (injected), `reload_snapshot`, `reload_open`, `reload_place`, `migrate_block` from the snapshot, `reload_swap`. `Reload.MigratesHpIntoV2InPlace` runs all of them with a fake build: V2's own code reads `hp = 37` and `ammo = 12` at the same base address, and V1's image is released.
- **Lifetimes decide where every byte goes.** The snapshot and V2's trial layout live in a reload arena reset at the start of every reload; the current layout lives in a layout arena reset only at a swap. `Reload.ResetsTheReloadArenaEveryReload` reloads V1 → V2 → V1 with one pair of arenas.
- **In place is safe because the copies read the snapshot.** V2's `init` rewrites the block before the plan exists, and copying from the block would read `0` (§7).
- **Every failure leaves V1 current with its own bytes**: a failed build, a candidate refused before it touches the block (`wrong_abi`, `snapshot_v1`, `zero_state`), and a candidate refused after it did (`init_fails`, `engine_bad`, a layout arena too small). Rejected modules are unloaded.
- **The real build plugs in**: `ReloadIntegration.RebuildsTheRealEngine`, run on purpose, reloads a freshly compiled engine into the same block.
- **`devenv` reloads on save**, keeps the engine's `frame` count across a field added in front of it, and refuses an incompatible change while V1 keeps running.

What you haven't proved: the loop itself has no unit test, only the manual run. The reload blocks the frame while the compiler runs. A state bigger than the 8 MB reload arena is refused rather than handled. And nothing checks that V2's `engine_update` is compatible with V1's: the host trusts the ABI version.

Next: back to the [roadmap](README.md). Arrays ([Lesson 15](15-array-migration-tutorial.md)) go through this same pipeline unchanged, because `migrate_block` already copies whatever the plan says.

## Sources and further reading

- Microsoft, [`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc): committing an already-committed page "does not cause the function to fail", which is what lets V2 commit inside V1's range without disturbing it.
- Microsoft, [`LoadLibraryA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibrarya): loading a module that's already loaded returns the existing one, which is why every engine build needs its own file name.
- WG14, [C99 draft N1256](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf): §7.21.2.1 for why `memcpy` between overlapping objects is undefined; §7.20.4.5 for `getenv`.
- sheredom, [`utest.h`](https://github.com/sheredom/utest.h): `UTEST_SKIP` for parked and opt-in tests.
- Microsoft, [Compiler warning C4996](https://learn.microsoft.com/en-us/cpp/error-messages/compiler-warnings/compiler-warning-level-3-c4996) and [`#pragma warning`](https://learn.microsoft.com/en-us/cpp/preprocessor/warning): why MSVC flags `getenv`, and how `suppress` limits the silence to one line.
- Ryan Fleury, [Untangling Lifetimes: The Arena Allocator](https://www.rfleury.com/p/untangling-lifetimes-the-arena-allocator): the per-lifetime arenas §1 applies to a reload.
