# 06 · Migrate opaque engine memory between two DLL builds

> [!info] What you'll accomplish
> 🔗 **Capture** a DLL's layout into a host arena and read it after unloading the DLL.
>
> ➡️ **Migrate** `hp` using two snapshots, and reject an incompatible candidate without losing the source.

Finish [the copy planner](01a-copy-plan-tutorial.md), [live region placement](02a-live-layout-tutorial.md), [arena allocation](03-arena-tutorial.md), and [generated tables](05-c-codegen-tutorial.md). Use the x64 Native Tools Command Prompt and the `memory_tests` Google Test project as the Windows host. Build and run the fixtures from `memorymigration/memory_test/` in the existing solution. The shared ABI and snapshot helper stay in `memorymigration/memory/`. No new project or reload loop yet.

**Where this fits in migration.** Step 05 proved that generated field rows drive the same planner as hand-written ones, but both fixtures were linked into the test executable. With a real DLL, a borrowed name can disappear when the module unloads. First prove ownership across one unload. Then connect the two live placements from Step 02a to the planner, and verify the candidate's normal read path reports `hp = 37` and `ammo = 12`.

## 1. Give the host and DLL a small, stable API

Use `engine_api.h` from Step 05 (`ENGINE_API_VERSION 2u`). The generated `memory.h` stays private to each build. The checked-in [`error.h`](../error.h) already has inline message storage; use the same `Error` on both sides.

If the DLL only copies `EngineLayout`, `regions` still points into the DLL. If it also copies the rows but not their names, `strcmp` still follows pointers into the DLL. [`FreeLibrary`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-freelibrary) unloads the module when its reference count reaches zero. A DLL address is not usable after that, even if the host still holds the pointer.

Call `engine_get_layout_size()` to get the bytes for a fresh metadata arena, then `engine_get_layout(block, block_size, &arena, &layout, &err)` to copy the rows and names. On `false`, read `err.message`, not `layout`. Keep the source and destination arenas alive and unmoved until planning is done. Pass `(NULL, 0)` for the fixed aggregate checkpoint and an initialized block for live placement. **State size and snapshot size are separate byte counts.**

![Runtime handoff: both DLLs fill host-owned metadata arenas. The host combines region and field offsets, then copies four state bytes from offset 12 in V1 to offset 20 in V2.](diagrams/dll-snapshot-migration.svg)

In the x64 live fixture, V2's `Player` starts at byte `16` and `hp` is four bytes into it. Which V1 data does the host still need to plan and copy after V1 unloads? Use `DllMigration.PlansAfterSourceUnload` in §6 to check that the captured source layout and the source state block survive. The test must not call a V1 export after unloading.

## 2. Generate `memory.h` and let the compiler measure it

Use the [Step 05 commands](05-c-codegen-tutorial.md#6.%20Wire%20the%20steps%20together) to link the codegen library into `devenv.exe` and have the host generate into `build/v1` and `build/v2`. V1 has `i32 hp`; V2 has `i32 ammo` followed by `i32 hp`. If you're assembling the Step 05 templates, copy the prefix and suffix from §3 first, then return to those commands.

## 3. Return a layout from inside the DLL

Here is the full expected `build/v2/memory_layout.inc` from the generator. The templates supply the prefix and suffix; the generator inserts the two tables. `COUNT` divides the array's byte size by one row's byte size, so use it only on arrays, not pointers. [`offsetof`](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.17) measures a member relative to its enclosing type. `_Alignof` is C11, so these fixtures use `/std:c11`; a C99-only port can supply type alignment through its platform boundary (for example, `__alignof` on MSVC).

```c file:memorymigration/memory_test/build/v2/memory_layout.inc
#include "engine_api.h"
#include "memory.h"
#include <stddef.h>

#define COUNT(array) ((uint32_t)(sizeof(array) / sizeof((array)[0])))
/* Parameter names differ from member names so .name and .kind stay intact. */
#define FIELD(storage_kind, T, member, C) \
    {.name = #member, .kind = storage_kind, .offset = offsetof(T, member), \
     .size = sizeof(C), .alignment = _Alignof(C)}
#define REGION(region_name, member, T, table) \
    {.name = region_name, .field_count = COUNT(table), \
     .offset = offsetof(EngineMemory, member), .size = sizeof(T), \
     .alignment = _Alignof(T), .fields = table}

static const FieldLayout fields_Player[] = {
    FIELD(STORAGE_I32, Player, ammo, int32_t),
    FIELD(STORAGE_I32, Player, hp, int32_t),
};
static const RegionLayout regions[] = {
    REGION("Player", region_Player, Player, fields_Player),
};

#include "layout_snapshot.inc"

#ifndef ENGINE_LAYOUT_EXPORT
#define ENGINE_LAYOUT_EXPORT __declspec(dllexport)
#endif

#ifdef ENGINE_LIVE_LAYOUT
static bool describe_live(const void *block, uint64_t size,
                          RegionLayout *region, EngineLayout *layout, Error *err);
#endif

ENGINE_LAYOUT_EXPORT uint32_t ENGINE_CALL engine_api_version(void)
{
    return ENGINE_API_VERSION;
}

ENGINE_LAYOUT_EXPORT size_t ENGINE_CALL engine_get_layout_size(void)
{
    size_t bytes = 0;
    if (!pack_layout(regions, COUNT(regions), NULL, NULL, &bytes)) {
        return 0;
    }
    return bytes;
}

ENGINE_LAYOUT_EXPORT bool ENGINE_CALL engine_get_layout(
    const void *block, uint64_t block_size, Arena *arena, EngineLayout *out, Error *err)
{
    if (!err) {
        return false;
    }
    if (!arena || !out || !arena->base || arena->used != 0) {
        return layout_error(err, "expected a fresh layout arena and output");
    }
    const uintptr_t base = (uintptr_t)arena->base;
    if (base % _Alignof(RegionLayout) || base % _Alignof(FieldLayout)) {
        return layout_error(err, "misaligned layout arena base");
    }
    EngineLayout layout = {
        .block_size = sizeof(EngineMemory),
        .block_alignment = _Alignof(EngineMemory),
        .region_count = COUNT(regions),
        .regions = regions,
    };
#ifdef ENGINE_LIVE_LAYOUT
    RegionLayout live_region = {0};
#endif
    if (block || block_size) {
#ifdef ENGINE_LIVE_LAYOUT
        if (!describe_live(block, block_size, &live_region, &layout, err)) {
            return false;
        }
        layout.regions = &live_region;
#else
        return layout_error(err, "this fixture only describes a fixed layout");
#endif
    }
    size_t bytes = 0;
    if (!pack_layout(layout.regions, layout.region_count, arena, &layout.regions, &bytes)) {
        return layout_error(err, "layout arena too small");
    }
    /* Publish only after every row and name has been copied. */
    arena->used = bytes;
    *out = layout;
    return true;
}

#undef ENGINE_LAYOUT_EXPORT
#undef REGION
#undef FIELD
#undef COUNT
```

Create `memorymigration/memory/layout_snapshot.inc` beside `generate_memory.c`. Don't add it as a separately compiled source: each version's generated `memory_layout.inc` includes it. A single packer measures and writes in the same order, so the two passes agree on padding. Both start at offset zero; the fill requires a base aligned for both row types. `malloc` supplies suitable alignment for these ordinary C struct types ([C99 §7.20.3](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)).

Count row bytes, padding, and names **including their terminators**. V1 stores `Player` and `hp`: `7 + 3 = 10` name bytes, on top of the rows and any padding. V2 adds a field row and five name bytes for `ammo`. `sizeof(EngineLayout)` counts none of those pointees. The root layout and `Error` are caller outputs, not part of the arena. The live fixture changes only numeric placement, not the names or row counts, so the size query doesn't need the state block.

```c file:memorymigration/memory/layout_snapshot.inc
#include <stdio.h>
#include <string.h>

static bool layout_error(Error *err, const char *message)
{
    SET_ERROR(err, "%s", message);
    return false;
}

/* A null arena measures offsets without forming backing-store pointers. */
static bool snapshot_slice(Arena *arena, size_t *used, size_t count,
                           size_t stride, size_t alignment, void **slice)
{
    if (count > SIZE_MAX / stride) {
        return false;
    }
    const size_t bytes = count * stride;
    const size_t remainder = *used % alignment;
    const size_t padding = remainder ? alignment - remainder : 0;
    const size_t limit = arena ? arena->capacity : SIZE_MAX;
    const size_t remaining = limit - *used; /* Prior slices fit the same limit. */
    if (padding > remaining || bytes > remaining - padding) {
        return false;
    }
    const size_t start = *used + padding;
    *slice = arena ? arena->base + start : NULL;
    *used = start + bytes;
    return true;
}

static bool snapshot_name(Arena *arena, size_t *used, const char *name,
                          const char **copy)
{
    const size_t bytes = strlen(name) + 1;
    void *slice = NULL;
    if (!snapshot_slice(arena, used, bytes, 1, 1, &slice)) {
        return false;
    }
    if (arena) {
        *copy = (const char *)memcpy(slice, name, bytes);
    }
    return true;
}

static bool pack_layout(const RegionLayout *source, uint32_t count,
                        Arena *arena, const RegionLayout **rows, size_t *bytes)
{
    size_t used = 0;
    void *slice = NULL;
    if (!snapshot_slice(arena, &used, count, sizeof(RegionLayout),
                        _Alignof(RegionLayout), &slice)) {
        return false;
    }
    RegionLayout *regions_copy = slice;
    for (uint32_t i = 0; i < count; ++i) {
        const RegionLayout *region = &source[i];
        if (!snapshot_slice(arena, &used, region->field_count, sizeof(FieldLayout),
                            _Alignof(FieldLayout), &slice)) {
            return false;
        }
        FieldLayout *fields_copy = slice;
        const char *region_name = NULL;
        if (!snapshot_name(arena, &used, region->name, &region_name)) {
            return false;
        }
        if (arena) {
            regions_copy[i] = *region;
            regions_copy[i].name = region_name;
            regions_copy[i].fields = region->field_count ? fields_copy : NULL;
        }
        for (uint32_t j = 0; j < region->field_count; ++j) {
            const FieldLayout *field = &region->fields[j];
            const char *field_name = NULL;
            if (!snapshot_name(arena, &used, field->name, &field_name)) {
                return false;
            }
            if (arena) {
                fields_copy[j] = *field;
                fields_copy[j].name = field_name;
            }
        }
    }
    if (arena) {
        *rows = regions_copy;
    }
    *bytes = used;
    return true;
}
```

The packer reads trusted private tables. It uses a temporary cursor so `arena->used` and `*out` don't change on failure, though unused scratch bytes may be overwritten. Don't overlap the arena buffer with the state block or the output structs. Compile and run [the Step 05 generated-table test](05-c-codegen-tutorial.md#7.%20Compile%20the%20generated%20tables%20and%20read%20them%20back) before introducing the loader.

## 4. Load just one DLL

Create `memorymigration/memory_test/engine_fixture.c` containing `#include "memory_layout.inc"`. Leave this source out of `memory_test.vcxproj`: the test invokes `cl /LD` to build it as an actual DLL. Generate `build/v1` as in §2, but **don't prebuild the snapshot DLL**. `/Ibuild\v1` selects the generated fixture. `/I..\memory` supplies the shared ABI dependencies and packer; don't add a generated `memory.h` or `memory_layout.inc` beside `engine_fixture.c`. The DLL and object land under `memory_test/build/v1/`.

After adding the test below and building the Google Test executable, run these commands from `memorymigration/memory_test/` in the **x64 Native Tools Command Prompt**. Use the executable path from your build output if it differs.

```cmd
set "ENGINE_TEST_DIR=%CD%"
..\x64\Debug\memory_test.exe --gtest_filter=DllMigration.LoadsOneLayout
```

That shell supplies `cl`, `INCLUDE`, and `LIB` to the child process. If you prefer Test Explorer, launch Visual Studio from the same developer environment and create the `.runsettings` file below under `memorymigration/memory_test/`. Replace the example with your absolute `memory_test` directory and select the file under **Test → Configure Run Settings** ([Microsoft run settings](https://learn.microsoft.com/en-us/visualstudio/test/configure-unit-tests-by-using-a-dot-runsettings-file)). The file supplies the test directory, not the compiler environment.

```xml file:memorymigration/memory_test/engine-fixtures.runsettings
<RunSettings>
  <RunConfiguration>
    <EnvironmentVariables>
      <ENGINE_TEST_DIR>C:\path\to\engine\memorymigration\memory_test</ENGINE_TEST_DIR>
    </EnvironmentVariables>
  </RunConfiguration>
</RunSettings>
```

Create `memorymigration/memory_test/dll_test.cpp` in `memory_tests`. Keep `pch.h` first. Reuse Step 05's `layout_capture.h`. [`LoadLibraryW`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryw) loads the fixture and [`GetProcAddress`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getprocaddress) resolves its exports. Check ABI version before using the new signatures. The compile helper uses [`CreateProcessW`](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessw) to run [`cl /LD`](https://learn.microsoft.com/en-us/cpp/build/reference/md-mt-ld-use-run-time-library) with `memory_test` as the working directory and the developer environment inherited from the test runner.

```c file:memorymigration/memory_test/dll_test.cpp
#include "pch.h"
#include "memory.h"
#include "layout_capture.h"
#include <windows.h>
#include <wchar.h>

typedef uint32_t (ENGINE_CALL *VersionFn)(void);

static bool GetTestDirectory(wchar_t *dir, DWORD capacity)
{
    const DWORD n = GetEnvironmentVariableW(L"ENGINE_TEST_DIR", dir, capacity);
    return n != 0 && n < capacity;
}

/* stem is a test-owned literal, not an arbitrary command-line argument. */
static bool BuildSnapshotDll(const wchar_t *stem, Error *err)
{
    wchar_t dir[1024], command[512];
    if (!GetTestDirectory(dir, 1024)) {
        SET_ERROR(err, "%s", "set ENGINE_TEST_DIR to the absolute memory_test path");
        return false;
    }
    int written = swprintf(command, 512,
        L"cl.exe /nologo /W4 /TC /std:c11 /LD /I..\\memory /Ibuild\\v1 "
        L"engine_fixture.c /Fobuild\\v1\\%ls.obj /Febuild\\v1\\%ls.dll", stem, stem);
    if (written < 0 || written >= 512) {
        SET_ERROR(err, "%s", "fixture build command too long");
        return false;
    }
    STARTUPINFOW startup = {0};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {0};
    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, dir,
                        &startup, &process)) {
        SET_ERROR(err, "could not start cl.exe (Win32 %lu)", GetLastError());
        return false;
    }
    const DWORD wait = WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exit_code = 0;
    const BOOL got_status = GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (wait != WAIT_OBJECT_0 || !got_status) {
        SET_ERROR(err, "%s", "could not collect cl.exe exit status");
        return false;
    }
    if (exit_code != 0) {
        SET_ERROR(err, "cl.exe failed with exit code %lu", exit_code);
        return false;
    }
    return true; /* Never load a leftover DLL after a failed build. */
}

static HMODULE LoadFixture(const wchar_t *relative)
{
    wchar_t dir[1024], path[1200];
    if (!GetTestDirectory(dir, 1024)) {
        return NULL;
    }
    int written = swprintf(path, 1200, L"%ls\\build\\%ls", dir, relative);
    if (written < 0 || written >= 1200) {
        return NULL;
    }
    return LoadLibraryW(path);
}

static bool CheckAbi(HMODULE dll, Error *err)
{
    VersionFn version = (VersionFn)GetProcAddress(dll, "engine_api_version");
    if (!version || version() != ENGINE_API_VERSION) {
        SET_ERROR(err, "%s", "missing or incompatible engine ABI");
        return false;
    }
    return true;
}

static bool CaptureFromDll(HMODULE dll, const void *block, uint64_t block_size,
                           Arena *arena, EngineLayout *layout, Error *err)
{
    if (!CheckAbi(dll, err)) {
        return false;
    }
    LayoutSizeFn measure = (LayoutSizeFn)GetProcAddress(dll, "engine_get_layout_size");
    LayoutFn fill = (LayoutFn)GetProcAddress(dll, "engine_get_layout");
    if (!measure || !fill) {
        SET_ERROR(err, "%s", "missing layout export");
        return false;
    }
    return CaptureLayout(measure, fill, block, block_size, arena, layout, err);
}

static bool InSnapshot(const Arena *arena, const void *ptr, size_t bytes)
{
    const uintptr_t base = (uintptr_t)arena->base;
    const uintptr_t addr = (uintptr_t)ptr;
    if (arena->used > arena->capacity || addr < base || addr - base > arena->used) {
        return false;
    }
    return bytes <= arena->used - (size_t)(addr - base);
}

static bool OwnsV1Layout(const Arena *arena, const EngineLayout *layout)
{
    if (layout->region_count != 1 || !InSnapshot(arena, layout->regions, sizeof(RegionLayout))) {
        return false;
    }
    const RegionLayout *region = layout->regions;
    return region->field_count == 1 &&
           InSnapshot(arena, region->name, sizeof("Player")) &&
           InSnapshot(arena, region->fields, sizeof(FieldLayout)) &&
           InSnapshot(arena, region->fields[0].name, sizeof("hp")) &&
           region->name[sizeof("Player") - 1] == '\0' &&
           region->fields[0].name[sizeof("hp") - 1] == '\0';
}

static void CheckOneLayout(const EngineLayout *layout)
{
    ASSERT_EQ(1u, layout->region_count);
    ASSERT_EQ(1u, layout->regions[0].field_count);
    EXPECT_STREQ("Player", layout->regions[0].name);
    EXPECT_STREQ("hp", layout->regions[0].fields[0].name);
    EXPECT_EQ(STORAGE_I32, layout->regions[0].fields[0].kind);
}

TEST(DllMigration, LoadsOneLayout)
{
    Error err = {0};
    ASSERT_TRUE(BuildSnapshotDll(L"engine_snapshot", &err)) << err.message;
    HMODULE dll = LoadFixture(L"v1\\engine_snapshot.dll");
    ASSERT_TRUE(dll != NULL) << "LoadLibraryW failed: " << GetLastError();
    Arena arena = {0};
    EngineLayout layout = {0};
    const bool captured = CaptureFromDll(dll, NULL, 0, &arena, &layout, &err);
    /* Reject shallow copies before testing anything after unload. */
    const bool owned = captured && OwnsV1Layout(&arena, &layout);
    const BOOL unloaded = FreeLibrary(dll);
    EXPECT_TRUE(unloaded);
    if (captured) {
        EXPECT_TRUE(owned);
        EXPECT_EQ(arena.capacity, arena.used);
    } else {
        ADD_FAILURE() << err.message;
    }
    if (owned && unloaded) {
        CheckOneLayout(&layout); /* Both names must survive FreeLibrary. */
    }
    free(arena.base);
}
```

> [!failure] Red
> For the first run, replace the body of `CaptureFromDll` with a stub that casts its inputs except `err` to `void`, sets `SET_ERROR(err, "%s", "capture not wired")`, and returns `false`. `DllMigration.LoadsOneLayout` reports that message. It does not read an invalid descriptor.

> [!success] Green
> Restore `CaptureFromDll` and rerun. Expect `cl` to create `build\v1\engine_snapshot.dll`, then one Google Test pass, including both name comparisons after `FreeLibrary`. Delete that DLL and rerun: the test should recreate it. If `cl.exe` can't start, run from the x64 Native Tools Command Prompt. If an export is missing, run `dumpbin /exports build\v1\engine_snapshot.dll` from `memory_test` and regenerate from the updated template.

**Predict, then verify a shallow copy.** If the top-level `EngineLayout` is copied but none of the rows or names are copied, which storage still belongs to the DLL? Predict which ownership check catches it before unload. Temporarily replace the packing and publish tail of `engine_get_layout` in `memorymigration/memory/templates/memory_layout_suffix.inc` with `*out = layout; return true;`. Regenerate V1 and rerun `LoadsOneLayout`. Expect the ownership check to fail instead of reading stale pointers after unload. Restore the template and regenerate V1 before continuing.

Append this test to `dll_test.cpp`. Pass one byte less than the queried size, then check that the error is still readable after the DLL is unloaded. Use a helper so a fatal assertion during the setup still returns control to the caller that unloads the DLL.

```c file:memorymigration/memory_test/dll_test.cpp
// ... (keep DllMigration.LoadsOneLayout above this test)

static void CheckShortArena(HMODULE dll, Error *err)
{
    ASSERT_TRUE(CheckAbi(dll, err)) << err->message;
    LayoutSizeFn measure = (LayoutSizeFn)GetProcAddress(dll, "engine_get_layout_size");
    LayoutFn fill = (LayoutFn)GetProcAddress(dll, "engine_get_layout");
    ASSERT_TRUE(measure && fill);
    const size_t bytes = measure();
    ASSERT_GT(bytes, 1u);
    Arena arena = {0};
    arena.base = (unsigned char *)malloc(bytes);
    ASSERT_TRUE(arena.base != NULL);
    arena.capacity = bytes - 1;
    EngineLayout layout = {0};
    layout.block_size = 123; /* Sentinel: failure must not publish a layout. */
    EXPECT_FALSE(fill(NULL, 0, &arena, &layout, err));
    EXPECT_EQ(0u, arena.used);
    EXPECT_EQ(123u, layout.block_size);
    EXPECT_EQ(nullptr, layout.regions);
    free(arena.base);
}

TEST(DllMigration, RejectsShortLayoutArena)
{
    Error err = {0};
    ASSERT_TRUE(BuildSnapshotDll(L"engine_short", &err)) << err.message;
    HMODULE dll = LoadFixture(L"v1\\engine_short.dll");
    ASSERT_TRUE(dll != NULL);
    CheckShortArena(dll, &err);
    EXPECT_TRUE(FreeLibrary(dll));
    EXPECT_STREQ("layout arena too small", err.message);
}
```

Run `DllMigration.RejectsShortLayoutArena`; expect one pass. If the short fill succeeds, check that you counted the final name's NUL byte and used the same packer for both calls.

## 5. Give each DLL its own live block

In `memorymigration/memory_test/engine_fixture.c`, replace the one-line fixture with this file. `ENGINE_LIVE_LAYOUT` enables the private live-placement hook. V2's larger `engine` array moves `Player` in the block. The table still measures each field relative to `Player`. The host asks for state size separately and never casts the block to `FixtureState`.

```c file:memorymigration/memory_test/engine_fixture.c
#define ENGINE_LIVE_LAYOUT
#include "memory_layout.inc"

#ifdef PLAYER_HAS_AMMO
#define ENGINE_WORDS 2
#else
#define ENGINE_WORDS 1
#endif

typedef struct { size_t player_offset; } FixtureIndex;
typedef struct {
    FixtureIndex index;
    int32_t engine[ENGINE_WORDS];
    Player player;
} FixtureState;

__declspec(dllexport) uint64_t ENGINE_CALL engine_state_size(void)
{
    return sizeof(FixtureState);
}

__declspec(dllexport) bool ENGINE_CALL engine_init(void *block, uint64_t size, Error *err)
{
    if (!err) {
        return false;
    }
    if (!block || size < sizeof(FixtureState)) {
        return layout_error(err, "state block too small");
    }
    FixtureState *state = block;
    *state = (FixtureState){0};
    state->index.player_offset = offsetof(FixtureState, player);
#ifdef PLAYER_HAS_AMMO
    state->player.ammo = 12;
#else
    state->player.hp = 37;
#endif
    return true;
}

static bool describe_live(const void *block, uint64_t size, RegionLayout *region,
                          EngineLayout *layout, Error *err)
{
    if (!block || size < sizeof(FixtureState)) {
        return layout_error(err, "invalid live state block");
    }
    const FixtureState *state = block;
    const size_t offset = state->index.player_offset;
    if (offset < sizeof(FixtureIndex) || offset > sizeof(FixtureState) - sizeof(Player)) {
        return layout_error(err, "Player offset outside live state");
    }
    *region = regions[0];
    /* Keep the generated fields; get the region placement from the instance. */
    region->offset = offset;
    layout->block_size = sizeof(FixtureState);
    layout->block_alignment = _Alignof(FixtureState);
    return true;
}

__declspec(dllexport) void ENGINE_CALL engine_read_values(
    const void *block, int32_t *hp, int32_t *ammo)
{
    const FixtureState *state = block;
    const unsigned char *bytes = block;
    const Player *player = (const Player *)(bytes + state->index.player_offset);
    *hp = (int32_t)player->hp;
#ifdef PLAYER_HAS_AMMO
    *ammo = player->ammo;
#else
    *ammo = 0;
#endif
}
```

Create `memorymigration/memory_test/schemas/player-bad.mem` by copying V2's schema and changing `i32 hp` to `u32 hp`. From `memorymigration/memory_test/`, generate that fixture and build all three DLLs. Stop on the first failed command so you don't test a stale module.

```cmd
mkdir build\bad
build\devenv.exe --generate schemas\player-bad.mem build\bad
cl /nologo /W4 /TC /std:c11 /LD /I..\memory /Ibuild\v1 engine_fixture.c /Fobuild\v1\engine.obj /Febuild\v1\engine_v1.dll
cl /nologo /W4 /TC /std:c11 /LD /DPLAYER_HAS_AMMO /I..\memory /Ibuild\v2 engine_fixture.c /Fobuild\v2\engine.obj /Febuild\v2\engine_v2.dll
cl /nologo /W4 /TC /std:c11 /LD /DPLAYER_HAS_AMMO /I..\memory /Ibuild\bad engine_fixture.c /Fobuild\bad\engine.obj /Febuild\bad\engine_bad.dll
```

## 6. Diff the descriptions into a copy plan

Append `DllMigration.MigratesMatchingHp` from the bottom of the next snippet to `dll_test.cpp`. Above it add a compiling stub: `static void RunMigration(const wchar_t *path, bool should_copy, bool unload_first) { (void)path; (void)should_copy; (void)unload_first; ADD_FAILURE() << "migration not wired"; }`.

> [!failure] Red
> `MigratesMatchingHp` reports `migration not wired`; the fixed snapshot and short-arena tests still pass.

Replace the stub with the helpers below. Add the other two cases after `MigratesMatchingHp` passes. [`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc) backs the state blocks; `CaptureLayout` allocates separate metadata arenas. Unloading code does **not** free the host's state block or either arena.

```c file:memorymigration/memory_test/dll_test.cpp
// ... (keep the fixed-layout and short-arena tests; replace the RunMigration stub)

typedef uint64_t (ENGINE_CALL *StateSizeFn)(void);
typedef bool (ENGINE_CALL *InitFn)(void *, uint64_t, Error *);
typedef void (ENGINE_CALL *ReadFn)(const void *, int32_t *, int32_t *);

typedef struct {
    HMODULE dll;
    MemoryBlock block;
    Arena layout_arena;
    EngineLayout layout;
    ReadFn read;
} Instance;

static bool OpenInstance(const wchar_t *path, Instance *out, Error *err)
{
    out->dll = LoadFixture(path);
    if (!out->dll) {
        SET_ERROR(err, "could not load fixture (Win32 %lu)", GetLastError());
        return false;
    }
    if (!CheckAbi(out->dll, err)) {
        return false;
    }
    StateSizeFn size = (StateSizeFn)GetProcAddress(out->dll, "engine_state_size");
    InitFn init = (InitFn)GetProcAddress(out->dll, "engine_init");
    out->read = (ReadFn)GetProcAddress(out->dll, "engine_read_values");
    if (!size || !init || !out->read) {
        SET_ERROR(err, "%s", "missing state export");
        return false;
    }
    const uint64_t bytes = size();
    if (!bytes || bytes > SIZE_MAX) {
        SET_ERROR(err, "%s", "invalid state size");
        return false;
    }
    out->block.capacity = (size_t)bytes;
    out->block.base = (unsigned char *)VirtualAlloc(NULL, out->block.capacity,
                                      MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!out->block.base) {
        SET_ERROR(err, "%s", "could not allocate state block");
        return false;
    }
    if (!init(out->block.base, out->block.capacity, err)) {
        return false;
    }
    return CaptureFromDll(out->dll, out->block.base, out->block.capacity,
                          &out->layout_arena, &out->layout, err);
}

static bool UnloadCode(Instance *instance)
{
    if (instance->dll && !FreeLibrary(instance->dll)) {
        return false;
    }
    instance->dll = NULL;
    instance->read = NULL; /* Never dispatch through an unloaded export. */
    return true;
}

static void CloseInstance(Instance *instance)
{
    EXPECT_TRUE(UnloadCode(instance));
    free(instance->layout_arena.base);
    if (instance->block.base) {
        VirtualFree(instance->block.base, 0, MEM_RELEASE);
    }
}

static void CheckMigration(Instance *source, const Instance *destination,
                           bool should_copy, bool unload_first)
{
    if (unload_first) {
        ASSERT_TRUE(OwnsV1Layout(&source->layout_arena, &source->layout));
        ASSERT_TRUE(UnloadCode(source));
    }
    /* No DLL calls are needed to diff or copy; both inputs belong to the host. */
    ASSERT_LE(source->layout.block_size, source->block.capacity);
    ASSERT_LE(destination->layout.block_size, destination->block.capacity);
    ASSERT_EQ(1u, source->layout.region_count);
    ASSERT_EQ(1u, destination->layout.region_count);
    ASSERT_NE(source->layout.regions[0].offset, destination->layout.regions[0].offset);
    CopyOp op = {0};
    size_t count = 0;
    const bool planned = build_copy_plan(&source->layout, &destination->layout, &op, 1, &count);
    ASSERT_EQ(should_copy, planned);
    if (planned) {
        ASSERT_EQ(1u, count);
        ASSERT_TRUE(copy_field(&source->block, &destination->block, op));
    } else {
        EXPECT_EQ(0u, count);
    }
    int32_t hp = 0, ammo = 0;
    destination->read(destination->block.base, &hp, &ammo);
    EXPECT_EQ(should_copy ? 37 : 0, hp);
    EXPECT_EQ(12, ammo);
    if (source->read) {
        source->read(source->block.base, &hp, &ammo);
        EXPECT_EQ(37, hp);
    }
}

static void RunMigration(const wchar_t *path, bool should_copy, bool unload_first)
{
    Instance source = {0}, destination = {0};
    Error source_err = {0}, destination_err = {0};
    const bool opened_source = OpenInstance(L"v1\\engine_v1.dll", &source, &source_err);
    const bool opened_destination = OpenInstance(path, &destination, &destination_err);
    if (!opened_source) {
        ADD_FAILURE() << source_err.message;
    }
    if (!opened_destination) {
        ADD_FAILURE() << destination_err.message;
    }
    if (opened_source && opened_destination) {
        CheckMigration(&source, &destination, should_copy, unload_first);
    }
    CloseInstance(&destination);
    CloseInstance(&source);
}

TEST(DllMigration, MigratesMatchingHp)
{
    RunMigration(L"v2\\engine_v2.dll", true, false);
}

TEST(DllMigration, PlansAfterSourceUnload)
{
    RunMigration(L"v2\\engine_v2.dll", true, true);
}

TEST(DllMigration, RejectsCandidateAndKeepsOldState)
{
    RunMigration(L"bad\\engine_bad.dll", false, false);
}
```

> [!success] Green
> Build `memory_tests` and run `DllMigration.MigratesMatchingHp`. Expect `hp = 37` and `ammo = 12` through V2's read export. If the region offsets are equal, check `/DPLAYER_HAS_AMMO` and that the live hook replaces the aggregate offset.

Now run `PlansAfterSourceUnload`. It checks that planning and copying still work once the outgoing DLL is gone. Run `RejectsCandidateAndKeepsOldState` too. The incompatible `hp` kind must prevent the copy, and V1 must still report `hp = 37`. From the same developer shell as §4, run the test executable with `--gtest_filter=DllMigration.*`. Expect five passes, including the two cases that compile their own DLLs.

**Keep rollback separate from snapshot lifetime.** The early-unload test proves that metadata and state bytes survive unloading. It can't keep dispatching to V1 if migration fails. For a transactional reload, keep V1 loaded while preparing and testing V2. On failure discard only V2; on success switch the active `(DLL, block)` pair, then unload V1. Release both metadata arenas when nothing uses their snapshots anymore.

Move on when all five DLL cases pass. That proves a one-shot attempt can migrate or reject safely under these fixture rules; it does not prove a live reload loop or array ownership. Next: [07 · Array migration](07-array-migration-tutorial.md). That extension may still need engine calls to resolve or allocate live array storage, even when metadata is already independent of the module. For a cross-platform comparison, read Microsoft’s [Using Run-Time Dynamic Linking](https://learn.microsoft.com/en-us/windows/win32/dlls/using-run-time-dynamic-linking) alongside POSIX [`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html).
