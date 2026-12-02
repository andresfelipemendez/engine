# 14 · Migrate opaque engine memory between two DLL builds

> [!info] What you'll accomplish
> 📏 **Measure** a layout snapshot with the same code that copies it, by teaching the arena to work in offsets.
>
> 📦 **Build** the fixture DLLs from `build` itself: the builder generates each `.mem` schema and compiles every fixture before it compiles the tests.
>
> 🔗 **Load** a DLL through the platform layer on Windows and POSIX, capture its layout into a host arena, and read it after the DLL unloads.
>
> 🧱 **Reserve** 32 GB of address space per engine instance and commit only the state size the DLL reports.
>
> ➡️ **Migrate** `hp` between two live engine blocks, and reject an incompatible candidate without touching the source.

**Prerequisites.** Finish [00 · Bootstrap](00-bootstrap-tutorial.md) through [04 · Test watch](04-test-watch-tutorial.md) (the builder, the platform layer, arenas, and the shared test arena), [07 · Copy plan](07-copy-plan-tutorial.md), [09 · Live layout](09-live-layout-tutorial.md), and [13 · Codegen](13-c-codegen-tutorial.md) through its acceptance tests. Run every command from the repository root: on Windows in the x64 Native Tools Command Prompt, on macOS or Linux in any terminal with `cc`. The lessons assume a 64-bit build.

## Where this fits

**Lesson 13 generates** each build's private `memory.h` and a `memory_layout.inc` whose tables the compiler measures. Nothing has compiled those tables yet, and nothing has loaded a DLL. This lesson does both, in two halves:

1. **In-process (§2–§3).** The arena learns to measure. A snapshot library copies a layout's rows and names into a host arena. `build` generates the fixture schemas, compiles the generated tables as C11 objects, and links them into the test program, where they're checked. No DLL is involved, so every function is a plain unit test.
2. **Across a DLL boundary (§4–§6).** `build` compiles the fixture DLLs. The platform layer loads them and finds their exports on Windows and POSIX. The host reserves each engine's block, captures each build's layout and state, unloads the source, and migrates.

![Runtime handoff: both DLLs fill host-owned metadata arenas. The host combines region and field offsets, then copies four state bytes from offset 12 in V1 to offset 20 in V2.](diagrams/dll-snapshot-migration.svg)

Lesson 18's reload pipeline is built from these pieces: it snapshots V1's layout into a per-reload arena, opens V2 beside V1, and calls `migrate_block`. Lesson 17 makes `build` produce real engine DLLs the same way it produces this lesson's fixtures.

**How every checkpoint works.** Every function with logic in it is public and gets its own tests. You write a test, add a stub so it compiles, watch an assertion fail, pass it with the simplest code (often a hard-coded value), then write the next test that breaks the shortcut. When a test passes on its first run, you break the code on purpose to prove the test can fail. If a check has to come before its test because the failing run would crash, the lesson says so and pins the check right after.

Red outputs below show clang's form, which prints both values (`Actual : 0 vs 16`). MSVC's C compiler prints only `Failure (Expected == Actual)` with the file and line ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60) explains why); `*_MSG` assertions print their message on both.

> [!tip] Porting from the Google Test version
> Your checkout has none of this lesson's files yet (no `arena_push`, `layout_snapshot.c`, or `engine_host.c`), so if you never started the Visual Studio version, skip this callout. If you did:
>
> - **Tests move to C files.** `arena_test.cpp`'s `ArenaPush` and `ArenaAlloc` tests go into `arena_test.c`; `snapshot_test.cpp` becomes `snapshot_test.c`; the `MigrateBlock` tests from `migrate_test.cpp` go into `memory_test.c`, reusing Lesson 07's `kV1Fields` and `kV2Fields`; `dll_test.cpp` becomes `dll_test.c`, and its `Platform.*` tests are now `Library.*`. `TEST` → `UTEST`, `<< err.message` → `ASSERT_TRUE_MSG(..., err.message)`, `nullptr` → `NULL` inside `EXPECT_TRUE(x == NULL)`, `= {}` → `= {0}`, `alignof(FieldLayout)` → `FIELD_ALIGN`, and `extern "C"` declarations lose the `extern "C"`.
> - **Memory comes from the test arena.** Every `alignas(8) unsigned char bytes[N]` and every `malloc`/`free` becomes `Arena *arena = test_arena_reset();` or a slice of it. `capture_layout` now carves from a parent arena instead of calling `malloc`, `engine_instance_open` takes that arena, and the engine block lives in pages the host reserves (§5.2).
> - **Delete** `platform_msvc.c`, `engine-fixtures.runsettings`, the `ENGINE_TEST_DIR` variable, `FixturePath`, `IsLoaded`, and the `memory_test\build\` folder. Fixtures now land in `out/generated/` and `out/fixtures/`, built by `build` (§3.6, §4.1); the `cl /LD` commands you typed become entries in `builder.c`.
> - **Verify the port:** after `build.exe` / `./build` passes, `out/memory_test '--filter=DllMigration.*'` reports `[  PASSED  ] 3 tests.` and `'--filter=EngineInstance.*'` reports 7.

Here is every file the lesson touches:

| File | What it holds | Compiled into |
| --- | --- | --- |
| `memorymigration/memory/arena.h/.c` | `arena_push` (new), `arena_alloc` | the test program; `build.exe`; every fixture DLL that copies a layout |
| `memorymigration/memory/layout_snapshot.h/.c` (new) | copy a layout into an arena; `capture_layout` | the test program; the same fixture DLLs |
| `memorymigration/memory/memory.h/.c` | `migrate_block` (new) | the test program |
| `memorymigration/memory/engine_host.h/.c` (new) | open and close modules and instances | the test program (Lesson 17's host too) |
| `memorymigration/memory/engine_api.h` | `ENGINE_EXPORT` (new, if Lesson 13 didn't add it) | everything above, and every generated output |
| `memorymigration/memory/templates/memory_layout_suffix.inc` | the exported functions every generated layout gets | each generated `memory_layout.inc` |
| `platform.h`, `msvc.c`, `posix.c` (repository root) | `library_symbol`, `unload_library` (new); POSIX `load_library` (new) | the test program; `build.exe` |
| `memorymigration/memory/builder.h/.c` | new test sources, `fixture_schemas`, `fixture_dll_commands` | the test program; `build.exe` |
| `build.c` (repository root) | `build_fixtures`: generate, then compile the DLLs | `build.exe` |
| `memorymigration/memory_test/*_fixture.c`, `fixture_probe.c` (new) | DLL sources | `out/fixtures/*.dll` or `*.so`, by `build` |
| `memorymigration/memory_test/generated_v1.c`, `generated_v2.c` (new) | include each build's generated `memory_layout.inc` under renamed exports (§3.6) | `out/fixtures/` objects, compiled as C11 by `build` and linked into the test program |
| `memorymigration/memory_test/schemas/player-bad.mem` (new) | the incompatible candidate: V2 with `u32 hp` (§5.1) | generated into `out/generated/bad` |
| `memorymigration/memory_test/snapshot_test.c`, `dll_test.c` (new); `arena_test.c`, `memory_test.c` | the tests | the test program |

## 1. Give the host and DLL a small, stable API

The host and every engine build share `engine_api.h` from [Lesson 13 §5](13-c-codegen-tutorial.md#5.%20Emit%20the%20tables%20and%20shared%20API) (`ENGINE_API_VERSION 2u`). The generated `memory.h` stays private to each build. The root [`error.h`](../error.h) has inline message storage, so an `Error` stays readable after the DLL that wrote it unloads.

The protocol has two calls. `engine_get_layout_size()` returns how many bytes a full copy of the layout needs. The host carves that many bytes from one of its arenas, then calls `engine_get_layout(block, block_size, &arena, &layout, &err)`, and the DLL copies its rows and names into the host's arena. On `false`, read `err.message`, not `layout`. **State size and snapshot size are separate byte counts**: the state block holds `hp`; the snapshot arena holds the description of where `hp` is.

Why copy at all? A layout is mostly pointers: `regions` points at rows, rows point at names and field rows. If the DLL hands back its own static tables, every pointer still aims into the DLL's image. [`FreeLibrary`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-freelibrary) on Windows and [`dlclose`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlclose.html) on POSIX may unmap that image once nothing holds it, and the host is left holding addresses that point at nothing.

![Left: a shallow copy's regions pointer leads into the DLL image, unmapped after FreeLibrary. Right: a deep copy's pointers all lead into a host arena.](diagrams/snapshot-ownership.svg)

**Predict:** in the left panel, how many separate pointers would the host have to fix to own the data? (One `regions`, one `name` per region, one `fields` per region, one `name` per field. The packer in §3 rewrites every one of them.) In this engine the host never "frees" the arena on the right: it resets the arena whose lifetime matches the layout ([Lesson 03](03-lifetimes-tutorial.md#1.%20Group%20allocations%20by%20when%20they%20die)).

## 2. Teach the arena to measure

The DLL has to answer "how many bytes do you need?" before any memory exists. The reliable way is to run the very code that will copy, but without writing anything, and count. If measuring and copying are two different functions, one day they'll disagree by a padding byte.

Your `arena_alloc` can't do that. It computes `arena->base + arena->used`, a pointer, and there's no base to add to when you're only counting. So split it in two:

- `arena_push(arena, size, alignment, &offset)`: pure offset arithmetic. It decides where the next slice starts, checks it fits, advances `used`, and reports the **offset**. It never forms a pointer, so it works with `base == NULL`.
- `arena_alloc(arena, size, alignment)`: calls `arena_push`, then turns the offset into a pointer.

A **measuring arena** is just `arena_init(&counter, NULL, SIZE_MAX)`: no memory, unlimited room. After a dry run, `counter.used` is the answer.

![Three byte grids. A measuring arena (NULL base) and a filling arena (8-aligned base) place a 3-byte slice at offset 0 and an 8-byte, 8-aligned slice at offset 8. An arena whose base is one past an aligned address places a 4-aligned slice at offset 3.](diagrams/arena-push.svg)

**Predict:** rows A and B get identical offsets. What has to be true about the filling arena's base for that to hold? (Row C answers it.)

Declare the new function in `memorymigration/memory/arena.h`, between `arena_init` and `arena_alloc`. Lesson 03 already added `<stdbool.h>`.

```c file:memorymigration/memory/arena.h
// ... existing Arena typedef ...

void arena_init(Arena *arena, void *memory, size_t capacity);
/* Reserves size bytes at the next alignment boundary and reports their offset from base.
   Forms no pointer, so it also works on a measuring arena whose base is NULL. */
bool arena_push(Arena *arena, size_t size, size_t alignment, size_t *offset);
void *arena_alloc(Arena *arena, size_t size, size_t alignment);

// ... existing arena_split and arena_reset ...
```

Add a stub to `arena.c`, after `arena_init`, that casts its four parameters to `void` and returns `false`. The tests go at the end of `memorymigration/memory_test/arena_test.c`, after your `Arena` tests, in a new set `ArenaPush`. `out/memory_test '--filter=ArenaPush.*'` runs just them (`out\memory_test.exe --filter=ArenaPush.*` on Windows).

Most of these tests use a measuring arena, so they need no memory at all. The one that needs real bytes takes them from the shared test arena, as Lesson 03 §5 does.

### 2.1 The first slice starts at offset 0

```c file:memorymigration/memory_test/arena_test.c
// ... existing Arena tests ...

UTEST(ArenaPush, ReturnsTheFirstOffset)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 4, 4, &offset));
    EXPECT_EQ((size_t)0, offset);
    EXPECT_EQ((size_t)4, arena.used);
}
```

> [!failure] Red
> `arena_push` returns `false`: `Expected : true`, `Actual : false`.

> [!success] Green
> Fake it.

```c file:memorymigration/memory/arena.c
bool arena_push(Arena *arena, size_t size, size_t alignment, size_t *offset)
{
    (void)size;
    (void)alignment;
    *offset = 0;
    arena->used = 4;
    return true;
}
```

### 2.2 Each slice starts where the last one ended

```c file:memorymigration/memory_test/arena_test.c
// ... existing ArenaPush tests ...

UTEST(ArenaPush, PlacesEachSliceAfterThePreviousOne)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    size_t first = 99;
    size_t second = 99;
    ASSERT_TRUE(arena_push(&arena, 4, 1, &first));
    ASSERT_TRUE(arena_push(&arena, 2, 1, &second));
    EXPECT_EQ((size_t)4, second);
    EXPECT_EQ((size_t)6, arena.used);
}
```

> [!failure] Red
> The second offset is `0` and `used` is `4` (`Actual : 4 vs 0`, `Actual : 6 vs 4`).

> [!success] Green
> Hand out the current cursor, then move it.

```c file:memorymigration/memory/arena.c
bool arena_push(Arena *arena, size_t size, size_t alignment, size_t *offset)
{
    (void)alignment;
    *offset = arena->used;
    arena->used += size;
    return true;
}
```

### 2.3 Pad to the alignment

```c file:memorymigration/memory_test/arena_test.c
// ... existing ArenaPush tests ...

UTEST(ArenaPush, PadsToTheAlignment)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 3, 1, &offset));
    ASSERT_TRUE(arena_push(&arena, 8, 8, &offset));
    EXPECT_EQ((size_t)8, offset);
    EXPECT_EQ((size_t)16, arena.used);
}
```

> [!failure] Red
> The 8-byte slice lands at offset `3`, which isn't a multiple of 8.

> [!success] Green
> Round the cursor up to the next multiple of `alignment`. This is the same padding rule as your `arena_alloc`, applied to the offset for now.

```c file:memorymigration/memory/arena.c
bool arena_push(Arena *arena, size_t size, size_t alignment, size_t *offset)
{
    /* The next line divides by alignment, so zero has to be refused first. */
    if (alignment == 0) {
        return false;
    }
    const size_t remainder = arena->used % alignment;
    size_t padding = 0;
    if (remainder != 0) {
        padding = alignment - remainder;
    }
    *offset = arena->used + padding;
    arena->used = *offset + size;
    return true;
}
```

The `alignment == 0` guard arrives before its test because the failing run would be a division by zero, a crash rather than an assertion. §2.8 pins it.

### 2.4 Align the address, not just the offset

Padding the *offset* is only right when `base` itself is aligned. Your `arena_alloc` aligned the real address, and that's what the CPU cares about. This test needs real bytes on a known boundary, so it takes 16 of them, 8-aligned, from the shared test arena:

```c file:memorymigration/memory_test/arena_test.c
// ... existing ArenaPush tests ...

UTEST(ArenaPush, AlignsTheAddressNotJustTheOffset)
{
    /* 16 real bytes on an 8-byte boundary, from the shared test arena. */
    unsigned char *bytes = arena_alloc(test_arena_reset(), 16, 8);
    ASSERT_TRUE(bytes != NULL);
    Arena arena;
    /* One byte past an 8-aligned address: offset 0 is not 4-aligned here. */
    arena_init(&arena, bytes + 1, 15);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 4, 4, &offset));
    EXPECT_EQ((size_t)3, offset);
    EXPECT_EQ((uintptr_t)0, (uintptr_t)(arena.base + offset) % 4);
}
```

`arena_test.c` already includes `test_arena.h` and `<stdint.h>` (Lesson 03 §5.1).

> [!failure] Red
> Offset `0` (`Actual : 3 vs 0`): `used % 4` is `0`, but the address `bytes + 1` isn't 4-aligned.

> [!success] Green
> Compute the remainder from the address. `arena.c` already includes `<stdint.h>` for `uintptr_t`.

```c file:memorymigration/memory/arena.c
    // ... keep the alignment == 0 guard ...
    /* Integer math, not pointer math: valid even when base is NULL, which counts as address 0. */
    const uintptr_t cursor_address = (uintptr_t)arena->base + arena->used;
    const size_t remainder = cursor_address % alignment;
    // ... keep the padding and the two assignments ...
```

**Why this works for measuring too.** With `base == NULL`, `(uintptr_t)arena->base` is `0` on every platform this engine targets (strictly, C leaves the integer value of a null pointer to the implementation). Address 0 is aligned for everything, so the measuring arena pads exactly like a filling arena whose base is aligned for the largest alignment it's asked for. That's rows A and B of the diagram. §3 checks the filling arena's alignment before relying on it.

### 2.5 Refuse a slice that doesn't fit

```c file:memorymigration/memory_test/arena_test.c
// ... existing ArenaPush tests ...

UTEST(ArenaPush, RefusesASliceThatDoesNotFit)
{
    Arena arena;
    arena_init(&arena, NULL, 8);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 6, 1, &offset));
    offset = 99;
    EXPECT_FALSE(arena_push(&arena, 4, 1, &offset));
    EXPECT_EQ((size_t)6, arena.used);
    EXPECT_EQ((size_t)99, offset);
}
```

> [!failure] Red
> The push succeeds and `used` becomes `10` in an 8-byte arena.

> [!success] Green
> Check the size against what's left, before writing `*offset` or `used`.

```c file:memorymigration/memory/arena.c
    // ... keep the guard, the address, and the padding ...
    const size_t bytes_remaining = arena->capacity - arena->used;
    if (size > bytes_remaining) {
        return false;
    }
    *offset = arena->used + padding;
    arena->used = *offset + size;
    return true;
```

### 2.6 Refuse padding that doesn't fit

```c file:memorymigration/memory_test/arena_test.c
// ... existing ArenaPush tests ...

UTEST(ArenaPush, RefusesPaddingThatDoesNotFit)
{
    Arena arena;
    arena_init(&arena, NULL, 6);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 5, 1, &offset));
    /* One byte is left, but reaching offset 8 takes three bytes of padding first. */
    EXPECT_FALSE(arena_push(&arena, 1, 8, &offset));
    EXPECT_EQ((size_t)5, arena.used);
}
```

> [!failure] Red
> One byte is left and the slice is one byte, so the check passes, but the three padding bytes push `used` to `9` in a 6-byte arena.

> [!success] Green
> Replace the single check with two, in this order. Rerun `ArenaPush.*`.

```c file:memorymigration/memory/arena.c
    const size_t bytes_remaining = arena->capacity - arena->used;
    if (padding > bytes_remaining) {
        return false;
    }
    /* Safe: the check above guarantees this subtraction can't wrap below zero. */
    if (size > bytes_remaining - padding) {
        return false;
    }
```

**Why two checks and not `padding + size > bytes_remaining`?** Both are unsigned. `padding + size` can wrap around to a small number when `size` is huge, and then the check passes. Checking `padding` first makes `bytes_remaining - padding` safe, and comparing `size` against it can't overflow. It's the same pair of checks Lesson 02 §5.1 put in `arena_alloc`.

### 2.7 Refuse an empty slice

```c file:memorymigration/memory_test/arena_test.c
// ... existing ArenaPush tests ...

UTEST(ArenaPush, RefusesAnEmptySlice)
{
    Arena arena;
    arena_init(&arena, NULL, 8);
    size_t offset = 99;
    EXPECT_FALSE(arena_push(&arena, 0, 1, &offset));
}
```

> [!failure] Red
> A zero-byte push succeeds.

> [!success] Green
> Add `if (size == 0) { return false; }` as the first check. A zero-size slice would get the same offset as the next real one, so two different things would appear to live at one address. Your `arena_alloc` already refused it (Lesson 02 §5.2), and so does the new version.

### 2.8 Refuse an alignment that isn't a power of two

```c file:memorymigration/memory_test/arena_test.c
// ... existing ArenaPush tests ...

UTEST(ArenaPush, RefusesAnAlignmentThatIsNotAPowerOfTwo)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    size_t offset = 99;
    EXPECT_FALSE(arena_push(&arena, 4, 6, &offset));
    EXPECT_FALSE(arena_push(&arena, 4, 0, &offset));
}
```

> [!failure] Red
> Alignment `6` is accepted. (Alignment `0` is already refused by §2.3's guard; this test pins it.)

> [!success] Green
> Copy your power-of-two check from `arena_alloc` (Lesson 02 §5.3) into `arena_push`, right after the `alignment == 0` guard. Every alignment C can produce is a power of two ([C11 §6.2.8 ¶4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf)); `6` can only be a mistake. Rerun `ArenaPush.*`.

### 2.9 Make `arena_alloc` use `arena_push`

```c file:memorymigration/memory_test/arena_test.c
// ... existing ArenaPush tests ...

UTEST(ArenaAlloc, ReturnsNullForAMeasuringArena)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    EXPECT_TRUE(arena_alloc(&arena, 4, 4) == NULL);
    EXPECT_EQ((size_t)0, arena.used);
}
```

> [!failure] Red
> The old `arena_alloc` returns `NULL + 0`, which compares equal to `NULL`, but it still advances `used` to `4` (`Actual : 0 vs 4`). Strictly, adding to a null pointer is undefined in C. It's harmless on the compilers this engine uses, and it's exactly the pointer math the new version stops doing.

> [!success] Green
> Replace the body of `arena_alloc`. Rerun `out/memory_test '--filter=Arena*'`: every `Arena` test from Lessons 02 and 03 is the safety net for this refactor, and `Arena*` also selects `ArenaPush` and `ArenaAlloc`.

Here is the whole of `memorymigration/memory/arena.c` at this point. Compare it with yours line by line. `arena_split` and `arena_reset` from Lesson 03 are unchanged; `arena_split` calls `arena_alloc`, so it inherits the new checks.

```c file:memorymigration/memory/arena.c
#include "arena.h"
#include <stdint.h>

void arena_init(Arena *arena, void *memory, size_t capacity)
{
    *arena = (Arena){
        .base = memory,
        .capacity = capacity,
        .used = 0,
    };
}

bool arena_push(Arena *arena, size_t size, size_t alignment, size_t *offset)
{
    /* An empty slice would share its offset with the next real one. */
    if (size == 0) {
        return false;
    }
    /* The padding below divides by alignment, so zero has to be refused first. */
    if (alignment == 0) {
        return false;
    }
    const bool is_power_of_two = (alignment & (alignment - 1)) == 0;
    if (!is_power_of_two) {
        return false;
    }

    const size_t bytes_remaining = arena->capacity - arena->used;
    /* Integer math, not pointer math: valid even when base is NULL, which counts as address 0. */
    const uintptr_t cursor_address = (uintptr_t)arena->base + arena->used;
    const size_t remainder = cursor_address % alignment;
    size_t padding = 0;
    if (remainder != 0) {
        padding = alignment - remainder;
    }

    if (padding > bytes_remaining) {
        return false;
    }
    /* Safe: the check above guarantees this subtraction can't wrap below zero. */
    if (size > bytes_remaining - padding) {
        return false;
    }

    *offset = arena->used + padding;
    arena->used = *offset + size;
    return true;
}

void *arena_alloc(Arena *arena, size_t size, size_t alignment)
{
    size_t offset = 0;
    /* A measuring arena has no memory to point into. */
    if (arena->base == NULL || !arena_push(arena, size, alignment, &offset)) {
        return NULL;
    }
    return arena->base + offset;
}

bool arena_split(Arena *parent, size_t bytes, size_t alignment, Arena *child)
{
    void *memory = arena_alloc(parent, bytes, alignment);
    if (memory == NULL) {
        return false;
    }
    arena_init(child, memory, bytes);
    return true;
}

void arena_reset(Arena *arena)
{
    arena->used = 0;
}
```

**Checkpoint.** `build.exe` / `./build` passes; `'--filter=ArenaPush.*'` reports `[  PASSED  ] 8 tests.` If an old `Arena` test fails now, compare its arguments with the five refusals at the top of `arena_push`: the order of the checks is the order of the tests that drove them.

## 3. Return a layout from inside the DLL

The snapshot code runs **inside each DLL**: the DLL knows its private tables and copies them into the arena the host lends it. It's also ordinary portable C, so the test program compiles it too, and the tests call it directly. Compiling the same `.c` file into both is deliberate: the library and the DLLs can't drift apart.

Create `memorymigration/memory/layout_snapshot.h` and `layout_snapshot.c`, and `memorymigration/memory_test/snapshot_test.c`. Add the two `.c` files to `TEST_SOURCES` in `memorymigration/memory/builder.c`, directly before `PLATFORM_SOURCE`, and the header to `TEST_HEADERS`:

```c file:memorymigration/memory/builder.c
#define TEST_SOURCES                \
    // ... existing entries through LIBRARY "memory.c" and the Lesson 12–13 files ...
    TESTS "snapshot_test.c",        \
    LIBRARY "layout_snapshot.c",    \
    PLATFORM_SOURCE

// ... existing test_compile_command ...

#define TEST_HEADERS                \
    // ... existing entries through LIBRARY "engine_api.h" ...
    LIBRARY "layout_snapshot.h",    \
    // ... existing platform.h, error.h, engine_string.h ...
```

The lists changed, so rerun the bootstrap script once (`build.bat` / `./build.sh`): `build.exe` carries its own compiled copy of them (Lesson 04 §3).

```c file:memorymigration/memory/layout_snapshot.h
#ifndef LAYOUT_SNAPSHOT_H
#define LAYOUT_SNAPSHOT_H

#include <stddef.h>
#include "engine_api.h"

/* C99 has no _Alignof: a type's alignment is the offset where it lands after one char. */
typedef struct { char c; RegionLayout row; } RegionAlignProbe;
typedef struct { char c; FieldLayout row; } FieldAlignProbe;
#define REGION_ALIGN offsetof(RegionAlignProbe, row)
#define FIELD_ALIGN offsetof(FieldAlignProbe, row)

/* Writes message to err and returns false, so failure paths stay one line. */
bool layout_error(Error *err, const char *message);

/* Declarations go here, one step at a time. */

#endif
```

```c file:memorymigration/memory/layout_snapshot.c
#include "layout_snapshot.h"
#include <stdint.h>
#include <string.h>

bool layout_error(Error *err, const char *message)
{
    SET_ERROR(err, "%s", message);
    return false;
}
```

`engine_api.h` brings in `Arena`, `Error`, the layout rows, and `ENGINE_CALL` (Lesson 13 §5); `error.h` includes `<stdio.h>` for `SET_ERROR` since Lesson 01. The probe structs are the same trick as Lesson 07's `I32AlignProbe`, named so that `offsetof` never defines a type (C23 makes a type defined inside `offsetof` undefined). They live in the header because a test uses `FIELD_ALIGN` too. `layout_error` is a one-line helper with no branch, so it gets no test of its own: every failure test below checks a message it wrote.

Put the fixtures every snapshot test shares at the top of `snapshot_test.c`: one region `Player` with one field `hp`, the same V1 shape Lesson 13 generates. `InArena` is how the tests check **ownership**: a pointer the host can keep must land inside the arena's used bytes.

```c file:memorymigration/memory_test/snapshot_test.c
#include "utest.h"
#include "layout_snapshot.h"
#include "memory.h"
#include "test_arena.h"
#include <stdint.h>
#include <string.h>

static const FieldLayout kPlayerFields[] = {
    { .name = "hp", .kind = STORAGE_I32, .offset = 0, .size = 4, .alignment = 4 },
};
static const RegionLayout kPlayerRegions[] = {
    { .name = "Player", .field_count = 1, .offset = 0, .size = 4, .alignment = 4,
      .fields = kPlayerFields },
};
static const EngineLayout kPlayerLayout = {
    .block_size = 4, .block_alignment = 4, .region_count = 1, .regions = kPlayerRegions,
};

/* True when `bytes` bytes starting at ptr lie inside the arena's used bytes. */
static bool InArena(const Arena *arena, const void *ptr, size_t bytes)
{
    const uintptr_t base = (uintptr_t)arena->base;
    const uintptr_t address = (uintptr_t)ptr;
    if (address < base) {
        return false;
    }
    const size_t start = (size_t)(address - base);
    return start <= arena->used && bytes <= arena->used - start;
}
```

`InArena` is a test helper with no assertions inside, so it can be a plain function: utest's `ASSERT_*` and `EXPECT_*` macros only work in a test body, where they write to the test's own result.

Most tests below use the shared test arena directly: `test_arena_reset()` returns an empty arena whose base is page-aligned, which is exactly the "fresh, aligned" arena the snapshot code expects. A test that needs a **smaller** arena takes real bytes from the shared one and advertises fewer (Lesson 03 §5).

### 3.1 `snapshot_name`: copy one string

```c file:memorymigration/memory/layout_snapshot.h
// ... existing layout_error ...
/* Copies name and its terminator into the arena. A measuring arena only counts the bytes. */
bool snapshot_name(Arena *arena, const char *name, const char **copy);
```

Stub: return `false`.

```c file:memorymigration/memory_test/snapshot_test.c
// ... fixtures and InArena ...

UTEST(SnapshotName, ReturnsTheSameSpelling)
{
    Arena *arena = test_arena_reset();
    const char *copy = NULL;
    ASSERT_TRUE(snapshot_name(arena, "hp", &copy));
    EXPECT_STREQ("hp", copy);
}
```

> [!failure] Red
> `snapshot_name` returns `false`.

> [!success] Green
> Fake it by **borrowing** the caller's string. This is exactly the shallow copy from §1's diagram, and the next two tests exist to catch it.

```c file:memorymigration/memory/layout_snapshot.c
bool snapshot_name(Arena *arena, const char *name, const char **copy)
{
    (void)arena;
    *copy = name;
    return true;
}
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotName tests ...

UTEST(SnapshotName, OnlyCountsWhenMeasuring)
{
    Arena counter;
    arena_init(&counter, NULL, SIZE_MAX);
    const char *copy = "untouched";
    ASSERT_TRUE(snapshot_name(&counter, "hp", &copy));
    /* Two letters plus the terminator. */
    EXPECT_EQ((size_t)3, counter.used);
    EXPECT_STREQ("untouched", copy);
}
```

> [!failure] Red
> `used` stays `0` (`Actual : 3 vs 0`), and `copy` was overwritten even though there's nowhere to copy to.

> [!success] Green
> Reserve the bytes, terminator included, and only touch `*copy` when there's memory. It still borrows; one test at a time.

```c file:memorymigration/memory/layout_snapshot.c
bool snapshot_name(Arena *arena, const char *name, const char **copy)
{
    /* Count the terminator: the copy must be a complete C string on its own. */
    const size_t bytes = strlen(name) + 1;
    size_t offset = 0;
    if (!arena_push(arena, bytes, 1, &offset)) {
        return false;
    }
    /* A measuring arena (NULL base) only counts; there is nothing to write into. */
    if (arena->base != NULL) {
        *copy = name;
    }
    return true;
}
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotName tests ...

UTEST(SnapshotName, CopiesTheBytesIntoTheArena)
{
    /* Every unwritten byte is 0xCD, so a missing terminator would show up as extra characters. */
    Arena *arena = test_arena_reset();
    const char *copy = NULL;
    ASSERT_TRUE(snapshot_name(arena, "hp", &copy));
    EXPECT_TRUE(copy == (const char *)arena->base);
    EXPECT_STREQ("hp", copy);
}
```

The shared arena's poison (Lesson 03 §4.4) does the job a `memset` to `'#'` would otherwise do: a copy that forgot its terminator would read `"hp\xCD\xCD…"`.

> [!failure] Red
> `copy == arena->base` fails: `copy` still points at the string literal.

> [!success] Green
> Replace `*copy = name;` with a real copy. `memcpy` returns its destination, so one line copies and records where.

```c file:memorymigration/memory/layout_snapshot.c
        *copy = memcpy(arena->base + offset, name, bytes);
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotName tests ...

UTEST(SnapshotName, RefusesANameThatDoesNotFit)
{
    /* Real storage, smaller advertised capacity: two bytes for a three-byte copy. */
    unsigned char *bytes = arena_alloc(test_arena_reset(), 16, 8);
    ASSERT_TRUE(bytes != NULL);
    Arena arena;
    arena_init(&arena, bytes, 2);
    const char *copy = NULL;
    EXPECT_FALSE(snapshot_name(&arena, "hp", &copy));
    EXPECT_EQ((size_t)0, arena.used);
}
```

It passes immediately: `arena_push` already refuses three bytes in a two-byte arena and leaves `used` alone. This is the payoff of §2: every fit check lives in one tested function, and everything built on it inherits the checks. Mutation check: change the `return false;` under the failed `arena_push` to `return true;` and watch `EXPECT_FALSE` fail. Restore it.

### 3.2 `pack_layout`: copy rows and names

![The V1 snapshot: a 48-byte RegionLayout row at 0x00, a 40-byte FieldLayout row at 0x30, then "Player" and a terminator at 0x58 and "hp" and a terminator at 0x5F, ending at 0x62 (98 bytes). region.fields points to 0x30, region.name to 0x58, fields[0].name to 0x5F.](diagrams/snapshot-pack.svg)

**Predict:** the order is region rows, then each region's field rows, then its names. Why do the rows come before the names? (Rows need 8-byte alignment and names need none. Putting the aligned things first means no padding for a single region; the diagram's last line shows where padding appears with two.)

```c file:memorymigration/memory/layout_snapshot.h
// ... existing snapshot_name ...
/* Copies count region rows, their field rows, and every name into the arena.
   Sets *rows to the copy (NULL when measuring). On failure the arena's cursor is partly advanced. */
bool pack_layout(const RegionLayout *source, uint32_t count, Arena *arena,
                 const RegionLayout **rows);
```

Stub: return `false`.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotName tests ...

UTEST(PackLayout, CopiesTheRegionValues)
{
    Arena *arena = test_arena_reset();
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, arena, &rows));
    EXPECT_EQ((uint32_t)1, rows[0].field_count);
    EXPECT_EQ((uint64_t)4, rows[0].size);
    EXPECT_STREQ("Player", rows[0].name);
}
```

> [!failure] Red
> `pack_layout` returns `false`, and the test stops at the `ASSERT_TRUE` before it reads `rows`.

> [!success] Green
> Fake it: `*rows = source; return true;` (cast `count` and `arena` to `void`). Borrowed again: the values are right, the ownership is wrong.

Before fixing ownership, make sure measuring and filling can never disagree. This test runs both and compares:

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing PackLayout tests ...

UTEST(PackLayout, MeasuresWhatItFills)
{
    Arena counter;
    arena_init(&counter, NULL, SIZE_MAX);
    Arena *arena = test_arena_reset();
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &counter, &rows));
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, arena, &rows));
    EXPECT_GE(counter.used, sizeof(RegionLayout));
    EXPECT_EQ(counter.used, arena->used);
}
```

> [!failure] Red
> The measuring arena's `used` is `0`: the fake reserves nothing.

> [!success] Green
> Reserve the region rows and copy them. Every write is guarded by `arena->base != NULL`, so the same code measures. Names and field rows are still borrowed through the row copy.

```c file:memorymigration/memory/layout_snapshot.c
bool pack_layout(const RegionLayout *source, uint32_t count, Arena *arena,
                 const RegionLayout **rows)
{
    size_t offset = 0;
    /* shortcut: a uint32_t count times a row size can't overflow a 64-bit size_t; add a check before a 32-bit port. */
    if (!arena_push(arena, count * sizeof(RegionLayout), REGION_ALIGN, &offset)) {
        return false;
    }
    RegionLayout *regions = NULL;
    if (arena->base != NULL) {
        regions = (RegionLayout *)(arena->base + offset);
    }
    for (uint32_t i = 0; i < count; ++i) {
        const RegionLayout *region = &source[i];
        /* Build each row on the stack, then store it: the same lines run when measuring. */
        RegionLayout copy = *region;
        if (regions != NULL) {
            regions[i] = copy;
        }
    }
    *rows = regions;
    return true;
}
```

`MeasuresWhatItFills` stays in the suite as a guard: every later step adds reservations, and this test fails the moment a reservation happens in one mode but not the other.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing PackLayout tests ...

UTEST(PackLayout, OwnsTheRegionRows)
{
    Arena *arena = test_arena_reset();
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, arena, &rows));
    EXPECT_TRUE(InArena(arena, rows, sizeof(RegionLayout)));
}
```

It passes. Mutation check: change `*rows = regions;` to `*rows = source;` and watch it fail. Restore it.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing PackLayout tests ...

UTEST(PackLayout, OwnsTheRegionName)
{
    Arena *arena = test_arena_reset();
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, arena, &rows));
    EXPECT_TRUE(InArena(arena, rows[0].name, sizeof("Player")));
}
```

> [!failure] Red
> `rows[0].name` still points at the literal `"Player"` in the test's fixture.

> [!success] Green
> Copy the name into the arena, between `RegionLayout copy = *region;` and storing the row. `snapshot_name` already handles measuring.

```c file:memorymigration/memory/layout_snapshot.c
        RegionLayout copy = *region;
        if (!snapshot_name(arena, region->name, &copy.name)) {
            return false;
        }
        // ... keep storing the row ...
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing PackLayout tests ...

UTEST(PackLayout, OwnsTheFieldRows)
{
    Arena *arena = test_arena_reset();
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, arena, &rows));
    ASSERT_TRUE(InArena(arena, rows[0].fields, sizeof(FieldLayout)));
    EXPECT_EQ((uint32_t)STORAGE_I32, rows[0].fields[0].kind);
    EXPECT_STREQ("hp", rows[0].fields[0].name);
}
```

> [!failure] Red
> `rows[0].fields` still points at the fixture's `kPlayerFields`. The `ASSERT_TRUE` stops the test before it reads through that pointer.

> [!success] Green
> Reserve the field rows right after the region's row copy starts (before its name, to match the diagram), copy each field, and point the row at the copies.

```c file:memorymigration/memory/layout_snapshot.c
        RegionLayout copy = *region;
        FieldLayout *fields = NULL;
        if (!arena_push(arena, region->field_count * sizeof(FieldLayout),
                        FIELD_ALIGN, &offset)) {
            return false;
        }
        if (arena->base != NULL) {
            fields = (FieldLayout *)(arena->base + offset);
        }
        if (!snapshot_name(arena, region->name, &copy.name)) {
            return false;
        }
        for (uint32_t j = 0; j < region->field_count; ++j) {
            FieldLayout field = region->fields[j];
            if (fields != NULL) {
                fields[j] = field;
            }
        }
        copy.fields = fields;
        // ... keep storing the row ...
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing PackLayout tests ...

UTEST(PackLayout, OwnsTheFieldNames)
{
    Arena *arena = test_arena_reset();
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, arena, &rows));
    EXPECT_TRUE(InArena(arena, rows[0].fields[0].name, sizeof("hp")));
}
```

> [!failure] Red
> The field row is in the arena, but its `name` still points at the literal `"hp"`.

> [!success] Green
> In the field loop, copy the name before storing the field:

```c file:memorymigration/memory/layout_snapshot.c
            FieldLayout field = region->fields[j];
            if (!snapshot_name(arena, field.name, &field.name)) {
                return false;
            }
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing PackLayout tests ...

UTEST(PackLayout, AcceptsARegionWithoutFields)
{
    static const RegionLayout empty[] = {
        { .name = "Empty", .field_count = 0, .offset = 0, .size = 0, .alignment = 1,
          .fields = NULL },
    };
    Arena *arena = test_arena_reset();
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(empty, 1, arena, &rows));
    EXPECT_TRUE(rows[0].fields == NULL);
}
```

> [!failure] Red
> `pack_layout` returns `false`: reserving `0 * sizeof(FieldLayout)` bytes is an empty slice, which `arena_push` refuses (§2.7).

> [!success] Green
> Only reserve field rows when there are fields; otherwise leave `fields` as `NULL`. Wrap the `arena_push` call and the pointer assignment in `if (region->field_count != 0) { … }`. Rerun `PackLayout.*` and `SnapshotName.*`.

Two pins finish the function. Both pass because `arena_push` already does the work:

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing PackLayout tests ...

UTEST(PackLayout, PadsFieldRowsThatFollowNames)
{
    static const FieldLayout armor[] = {
        { .name = "armor", .kind = STORAGE_I32, .offset = 0, .size = 4, .alignment = 4 },
    };
    static const RegionLayout two[] = {
        { .name = "Player", .field_count = 1, .offset = 0, .size = 4, .alignment = 4,
          .fields = kPlayerFields },
        { .name = "Enemy", .field_count = 1, .offset = 4, .size = 4, .alignment = 4,
          .fields = armor },
    };
    Arena *arena = test_arena_reset();
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(two, 2, arena, &rows));
    /* Enemy's field rows come right after the names "Player" and "hp". */
    EXPECT_EQ((uintptr_t)0, (uintptr_t)rows[1].fields % FIELD_ALIGN);
    EXPECT_STREQ("armor", rows[1].fields[0].name);
}

UTEST(PackLayout, FailsWhenTheArenaIsTooSmall)
{
    Arena counter;
    arena_init(&counter, NULL, SIZE_MAX);
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &counter, &rows));
    unsigned char *bytes = arena_alloc(test_arena_reset(), 256, 8);
    ASSERT_TRUE(bytes != NULL);
    Arena arena;
    /* One byte less than the measured size. */
    arena_init(&arena, bytes, counter.used - 1);
    EXPECT_FALSE(pack_layout(kPlayerRegions, 1, &arena, &rows));
}
```

Mutation check for the first one: pass `1` instead of `FIELD_ALIGN` when reserving field rows. `Enemy`'s rows then start at offset 146 (`0x92`), right after `"hp\0"`, instead of 152 (`0x98`). 146 is even but not 8-aligned (146 % 8 = 2), and the `% FIELD_ALIGN` check fails. It fails on the measured address, not with a crash: storing a `FieldLayout` at a misaligned address is undefined behavior that merely happens to work on x64 and arm64, which is why the test checks the alignment instead of waiting for a fault. Restore it.

Mutation check for the second one: in the field loop, delete the `return false;` under the field-name `snapshot_name` call. The three bytes for `"hp\0"` no longer fit, the row keeps its borrowed name, the pack "succeeds", and `EXPECT_FALSE` fails. Restore it.

**Why this works.** Every pointer the host will follow (`regions`, each `name`, each `fields`) is rewritten to an address `arena_push` handed out, so all of them land inside the arena. Every byte is reserved through `arena_push`, so a measuring run counts exactly the bytes a filling run copies. Building each row on the stack (`copy`, `field`) and storing it only when there's memory lets one body of code serve both modes.

### 3.3 `snapshot_size`: the answer to "how many bytes?"

```c file:memorymigration/memory/layout_snapshot.h
// ... existing pack_layout ...
/* Bytes snapshot_layout needs for this layout in a fresh, aligned arena; 0 if it can't be packed. */
size_t snapshot_size(const EngineLayout *layout);
```

Stub: return `0`.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing PackLayout tests ...

UTEST(SnapshotSize, CountsRowsNamesAndTerminators)
{
    EXPECT_EQ(sizeof(RegionLayout) + sizeof(FieldLayout) + sizeof("Player") + sizeof("hp"),
              snapshot_size(&kPlayerLayout));
}
```

> [!failure] Red
> `0` instead of `98` on a 64-bit build (48 + 40 + 7 + 3).

> [!success] Green
> Fake it: return that exact expression.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotSize tests ...

UTEST(SnapshotSize, MeasuresTheLayoutItIsGiven)
{
    static const FieldLayout fields[] = {
        { .name = "ammo", .kind = STORAGE_I32, .offset = 0, .size = 4, .alignment = 4 },
        { .name = "hp", .kind = STORAGE_I32, .offset = 4, .size = 4, .alignment = 4 },
    };
    static const RegionLayout regions[] = {
        { .name = "Player", .field_count = 2, .offset = 0, .size = 8, .alignment = 4,
          .fields = fields },
    };
    const EngineLayout layout = {
        .block_size = 8, .block_alignment = 4, .region_count = 1, .regions = regions,
    };
    EXPECT_EQ(sizeof(RegionLayout) + 2 * sizeof(FieldLayout) +
              sizeof("Player") + sizeof("ammo") + sizeof("hp"),
              snapshot_size(&layout));
}
```

> [!failure] Red
> The fake still answers 98 (`Actual : 143 vs 98`).

> [!success] Green
> Measure with a counting arena:

```c file:memorymigration/memory/layout_snapshot.c
size_t snapshot_size(const EngineLayout *layout)
{
    Arena counter;
    arena_init(&counter, NULL, SIZE_MAX);
    const RegionLayout *unused = NULL;
    if (!pack_layout(layout->regions, layout->region_count, &counter, &unused)) {
        return 0;
    }
    return counter.used;
}
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotSize tests ...

UTEST(SnapshotSize, ReturnsZeroForALayoutWithoutRegions)
{
    const EngineLayout layout = {
        .block_size = 0, .block_alignment = 1, .region_count = 0, .regions = NULL,
    };
    EXPECT_EQ((size_t)0, snapshot_size(&layout));
}
```

It passes: zero region rows is an empty slice, so packing fails and the size is `0`. That's the ABI's "no valid size" answer, and `capture_layout` (§3.5) refuses it. Mutation check: make the failure branch `return SIZE_MAX;` and watch the test fail, which proves the `0` comes from that branch. Restore it.

### 3.4 `snapshot_layout`: publish an owned copy

```c file:memorymigration/memory/layout_snapshot.h
// ... existing snapshot_size ...
/* Packs layout into a fresh, aligned arena and publishes the copy in *out.
   On failure: returns false, writes err, and leaves *arena and *out unchanged. */
bool snapshot_layout(const EngineLayout *layout, Arena *arena, EngineLayout *out, Error *err);
```

Stub: return `false`.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotSize tests ...

UTEST(SnapshotLayout, PublishesTheLayoutValues)
{
    Arena *arena = test_arena_reset();
    EngineLayout out = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(snapshot_layout(&kPlayerLayout, arena, &out, &err), err.message);
    EXPECT_EQ((uint64_t)4, out.block_size);
    ASSERT_EQ((uint32_t)1, out.region_count);
    EXPECT_STREQ("hp", out.regions[0].fields[0].name);
}
```

> [!failure] Red
> `snapshot_layout` returns `false` with an empty message.

> [!success] Green
> Fake it with the shallow copy from §1's diagram: `*out = *layout; return true;`.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotLayout tests ...

UTEST(SnapshotLayout, OwnsEveryRowAndName)
{
    Arena *arena = test_arena_reset();
    EngineLayout out = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(snapshot_layout(&kPlayerLayout, arena, &out, &err), err.message);
    const RegionLayout *region = out.regions;
    EXPECT_TRUE(InArena(arena, region, sizeof(RegionLayout)));
    EXPECT_TRUE(InArena(arena, region->name, sizeof("Player")));
    EXPECT_TRUE(InArena(arena, region->fields, sizeof(FieldLayout)));
    EXPECT_TRUE(InArena(arena, region->fields[0].name, sizeof("hp")));
    EXPECT_EQ(snapshot_size(&kPlayerLayout), arena->used);
}
```

> [!failure] Red
> All four `InArena` checks fail and `arena->used` is `0`. This is the test that catches a shallow copy **before** any DLL unloads. Reading those pointers after an unload would crash or read garbage; this check fails cleanly.

> [!success] Green
> Pack into the arena and publish the packed rows:

```c file:memorymigration/memory/layout_snapshot.c
bool snapshot_layout(const EngineLayout *layout, Arena *arena, EngineLayout *out, Error *err)
{
    (void)err;
    EngineLayout copy = *layout;
    if (!pack_layout(layout->regions, layout->region_count, arena, &copy.regions)) {
        return false;
    }
    *out = copy;
    return true;
}
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotLayout tests ...

UTEST(SnapshotLayout, RejectsAnArenaThatIsNotFresh)
{
    Arena *arena = test_arena_reset();
    /* Someone else already took 8 bytes. */
    ASSERT_TRUE(arena_alloc(arena, 8, 8) != NULL);
    EngineLayout out = {0};
    Error err = {0};
    EXPECT_FALSE(snapshot_layout(&kPlayerLayout, arena, &out, &err));
    EXPECT_STREQ("expected a fresh layout arena and output", err.message);
}
```

> [!failure] Red
> The pack succeeds after the 8 bytes someone else already used.

> [!success] Green
> Refuse anything but a fresh arena and real outputs, before touching them. The `NULL` checks come in the same step because the failing run for a `NULL` arena would be a null dereference, not an assertion; the next test pins them.

```c file:memorymigration/memory/layout_snapshot.c
    /* Checked first: every later line dereferences these. */
    if (arena == NULL || out == NULL || arena->base == NULL || arena->used != 0) {
        return layout_error(err, "expected a fresh layout arena and output");
    }
```

Remove the `(void)err;` line. Why fresh? `snapshot_size` measured from offset 0. An arena that's partly used would need a different amount of padding.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotLayout tests ...

UTEST(SnapshotLayout, RejectsAMissingArena)
{
    EngineLayout out = {0};
    Error err = {0};
    EXPECT_FALSE(snapshot_layout(&kPlayerLayout, NULL, &out, &err));
    EXPECT_STREQ("expected a fresh layout arena and output", err.message);
}

UTEST(SnapshotLayout, RejectsAMisalignedBase)
{
    unsigned char *bytes = arena_alloc(test_arena_reset(), 256, 8);
    ASSERT_TRUE(bytes != NULL);
    Arena arena;
    arena_init(&arena, bytes + 1, 255);
    EngineLayout out = {0};
    Error err = {0};
    EXPECT_FALSE(snapshot_layout(&kPlayerLayout, &arena, &out, &err));
    EXPECT_STREQ("misaligned layout arena base", err.message);
}
```

> [!failure] Red
> `RejectsAMissingArena` passes: it pins the `NULL` check written early. Mutation check: add `if (arena == NULL) { return true; }` above the combined check and watch `EXPECT_FALSE` fail; then remove it. (Deleting `arena == NULL ||` instead would dereference `NULL`, a crash rather than a failed assertion.) `RejectsAMisalignedBase` fails: `arena_push` quietly pads the first row by 7 bytes, so the copy succeeds.

> [!success] Green
> Check the base's alignment right after the fresh-arena check.

```c file:memorymigration/memory/layout_snapshot.c
    /* snapshot_size measured from address 0; only an aligned base pads the same way. */
    const uintptr_t base = (uintptr_t)arena->base;
    if (base % REGION_ALIGN != 0 || base % FIELD_ALIGN != 0) {
        return layout_error(err, "misaligned layout arena base");
    }
```

**Why refuse instead of padding?** The host hands over exactly `snapshot_size()` bytes. At a misaligned base the first row needs up to 7 bytes of padding that nobody paid for, so the copy could run out of room near the end. An explicit, early error beats a confusing "too small" later.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotLayout tests ...

UTEST(SnapshotLayout, ChangesNothingWhenTheArenaIsTooSmall)
{
    unsigned char *bytes = arena_alloc(test_arena_reset(), 256, 8);
    ASSERT_TRUE(bytes != NULL);
    Arena arena;
    arena_init(&arena, bytes, snapshot_size(&kPlayerLayout) - 1);
    /* Sentinel: a failed call must not publish anything. */
    EngineLayout out = { .block_size = 123 };
    Error err = {0};
    EXPECT_FALSE(snapshot_layout(&kPlayerLayout, &arena, &out, &err));
    EXPECT_STREQ("layout arena too small", err.message);
    EXPECT_EQ((size_t)0, arena.used);
    EXPECT_EQ((uint64_t)123, out.block_size);
}
```

> [!failure] Red
> The message is empty and `arena.used` is no longer `0`: `pack_layout` advanced the caller's cursor before it ran out of room.

> [!success] Green
> Pack into a **copy** of the arena. Only a complete pack is published. Rerun `SnapshotLayout.*`.

```c file:memorymigration/memory/layout_snapshot.c
    // ... keep both checks ...
    /* Pack into a copy of the cursor so a failure leaves the caller's arena unchanged. */
    Arena scratch = *arena;
    EngineLayout copy = *layout;
    if (!pack_layout(layout->regions, layout->region_count, &scratch, &copy.regions)) {
        return layout_error(err, "layout arena too small");
    }
    /* Publish only after every row and name has been copied. */
    arena->used = scratch.used;
    *out = copy;
    return true;
}
```

`Arena scratch = *arena;` copies three numbers, not the buffer. Both cursors point at the same memory, so the rows are written where they belong, but only the caller's `used` decides whether they count. A failed pack may leave stray bytes past `used`; nothing reads them. You'll use the same trick in §3.5 and in `build.c`.

**Known limitation.** A layout with no regions also reports `"layout arena too small"`, which is misleading: `pack_layout` asks `arena_push` for an empty slice and gets refused (§2.7), however big the arena is. The protocol never gets here with such a layout, because `snapshot_size` returns `0` for it and `capture_layout` stops with `"invalid layout arena size"` first. If you ever call `snapshot_layout` directly on an empty layout, give `region_count == 0` its own message and test.

### 3.5 `capture_layout`: the host side of the protocol

![capture_layout: measure gives a byte count (zero is an error, nothing carved); split a child arena of that size from a copy of the parent's cursor and call fill; on success the parent's used advances, on failure the parent is untouched.](diagrams/14-capture-layout.svg)

This one belongs to the host. It takes the DLL's two exports as function pointers, which makes it testable with fake producers: no DLL needed. The bytes come from a **parent** arena the caller chooses, and its lifetime decides how long the layout lives: the host's lifetime arena for the running engine, the reload's snapshot arena for a candidate (Lesson 03 §1). The tests pass the shared test arena.

```c file:memorymigration/memory/layout_snapshot.h
// ... existing snapshot_layout ...
/* Asks measure for a size, carves that many bytes from parent, and lets fill copy a layout into them.
   On failure parent->used is unchanged. */
bool capture_layout(LayoutSizeFn measure, LayoutFn fill, const void *block, uint64_t block_size,
                    Arena *parent, EngineLayout *out, Error *err);
```

Stub: return `false`. Add the fake producers to `snapshot_test.c`. C99 has no unnamed parameters, so each unused one gets a `(void)` cast.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing SnapshotLayout tests ...

static size_t ENGINE_CALL MeasureSixteen(void)
{
    return 16;
}

static size_t ENGINE_CALL MeasureZero(void)
{
    return 0;
}

static bool ENGINE_CALL FillOneByte(const void *block, uint64_t block_size, Arena *arena,
                                    EngineLayout *out, Error *err)
{
    (void)block;
    (void)block_size;
    (void)err;
    arena->base[0] = 7;
    arena->used = 1;
    out->region_count = 1;
    return true;
}

static bool ENGINE_CALL FillFails(const void *block, uint64_t block_size, Arena *arena,
                                  EngineLayout *out, Error *err)
{
    (void)block;
    (void)block_size;
    (void)arena;
    (void)out;
    return layout_error(err, "fill failed");
}

UTEST(CaptureLayout, CarvesTheMeasuredBytesFromTheParent)
{
    Arena *parent = test_arena_reset();
    EngineLayout out = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(capture_layout(MeasureSixteen, FillOneByte, NULL, 0, parent, &out, &err),
                    err.message);
    /* The parent counts all 16 measured bytes, even though fill used one. */
    EXPECT_EQ((size_t)16, parent->used);
    EXPECT_EQ(7, parent->base[0]);
    EXPECT_EQ((uint32_t)1, out.region_count);
}
```

> [!failure] Red
> `capture_layout` returns `false`.

> [!success] Green
> Measure, split a child of that size from the parent, and let `fill` write into it. (The fill-failure test below shows why splitting straight from the parent isn't good enough.)

```c file:memorymigration/memory/layout_snapshot.c
bool capture_layout(LayoutSizeFn measure, LayoutFn fill, const void *block, uint64_t block_size,
                    Arena *parent, EngineLayout *out, Error *err)
{
    const size_t bytes = measure();
    Arena child;
    /* Checked before its test: fill would write through an uninitialized child. */
    if (!arena_split(parent, bytes, REGION_ALIGN, &child)) {
        return layout_error(err, "layout arena too small");
    }
    return fill(block, block_size, &child, out, err);
}
```

The split check arrives before its test because without it a failed split leaves `child` uninitialized and `fill` writes through a garbage pointer. `RefusesAParentWithoutRoom` pins it below. `arena_split` (Lesson 03) aligns the child to `REGION_ALIGN`, 8 on 64-bit builds, so `snapshot_layout`'s alignment check passes; `FIELD_ALIGN` is also 8 there.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing CaptureLayout tests ...

UTEST(CaptureLayout, RejectsAZeroSize)
{
    Arena *parent = test_arena_reset();
    EngineLayout out = {0};
    Error err = {0};
    EXPECT_FALSE(capture_layout(MeasureZero, FillOneByte, NULL, 0, parent, &out, &err));
    EXPECT_STREQ("invalid layout arena size", err.message);
    EXPECT_EQ((size_t)0, parent->used);
}
```

> [!failure] Red
> The capture fails for the wrong reason: `Expected : "invalid layout arena size"`, `Actual : "layout arena too small"`. A zero-byte split is an empty allocation, which `arena_alloc` refuses (Lesson 02 §5.2). The parent has 64 MB free, so "too small" sends whoever reads it looking in the wrong place.

> [!success] Green
> Refuse `bytes == 0` right after `measure()`, before the split.

```c file:memorymigration/memory/layout_snapshot.c
    const size_t bytes = measure();
    /* Zero means the DLL couldn't measure its layout: a different problem from a full parent. */
    if (bytes == 0) {
        return layout_error(err, "invalid layout arena size");
    }
    // ... keep the split and the fill ...
```

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing CaptureLayout tests ...

UTEST(CaptureLayout, RefusesAParentWithoutRoom)
{
    unsigned char *bytes = arena_alloc(test_arena_reset(), 64, 8);
    ASSERT_TRUE(bytes != NULL);
    Arena parent;
    /* Eight bytes advertised; the DLL asks for sixteen. */
    arena_init(&parent, bytes, 8);
    EngineLayout out = {0};
    Error err = {0};
    EXPECT_FALSE(capture_layout(MeasureSixteen, FillOneByte, NULL, 0, &parent, &out, &err));
    EXPECT_STREQ("layout arena too small", err.message);
    EXPECT_EQ((size_t)0, parent.used);
}
```

It passes: it pins the split check written early. Mutation check: change that branch to `return false;` without the message and watch `EXPECT_STREQ` fail on an empty message. Restore it. (Deleting the check would hand `fill` an uninitialized child, a crash rather than an assertion.)

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing CaptureLayout tests ...

UTEST(CaptureLayout, LeavesTheParentUnchangedWhenFillFails)
{
    Arena *parent = test_arena_reset();
    EngineLayout out = {0};
    Error err = {0};
    EXPECT_FALSE(capture_layout(MeasureSixteen, FillFails, NULL, 0, parent, &out, &err));
    EXPECT_STREQ("fill failed", err.message);
    EXPECT_EQ((size_t)0, parent->used);
}
```

> [!failure] Red
> The error is right, but `Expected : ((size_t)0) == (parent->used)`, `Actual : 0 vs 16`: the split already counted 16 bytes the caller will never use.

> [!success] Green
> Split from a **copy** of the parent's cursor, the §3.4 trick again, and publish `used` only after `fill` succeeds. Rerun `CaptureLayout.*`.

```c file:memorymigration/memory/layout_snapshot.c
    // ... keep measure() and the zero check ...
    /* Split from a copy of the parent's cursor; the parent moves only if fill succeeds. */
    Arena cursor = *parent;
    Arena child;
    /* Checked before its test: fill would write through an uninitialized child. */
    if (!arena_split(&cursor, bytes, REGION_ALIGN, &child)) {
        return layout_error(err, "layout arena too small");
    }
    if (!fill(block, block_size, &child, out, err)) {
        return false;
    }
    parent->used = cursor.used;
    return true;
}
```

The earlier Visual Studio version `malloc`ed a scratch buffer here and `free`d it on failure. A copied cursor does the same job with no allocation and nothing to free: a failed capture simply never publishes its bytes.

**Checkpoint.** `out/memory_test '--filter=CaptureLayout.*'` reports `[  PASSED  ] 4 tests.` The whole suite still passes.

### 3.6 Compile the generated tables and capture them

Now compile the generator's output. This is the first checkpoint that checks the generated text as C and uses the measured field offsets to copy state.

Two facts shape how. The generated files must exist **before** anything includes them, so `build` generates them, in-process, as its first step. And they're **C11**: Lesson 13's `FIELD` and `REGION` macros use `_Alignof`, and Lesson 13 leaves it to whoever compiles the generated layout to compile it as C11 (a C99 probe struct can't be declared inside an initializer, which is where those macros expand). The test program stays C99 under `-pedantic`, which would warn on every `_Alignof`. So `build` compiles each generated layout **on its own** into an object file, with `-std=c11` (`cl` is already `/std:c11`), and the test program links those objects. Mixing C99 and C11 objects is safe: the language mode changes what the compiler accepts, not how it lays out structs or calls functions.

The order inside `build` becomes: generate the schemas, run each fixture command, then compile and run the tests. §4.1 adds the fixture DLLs to the same command list.

**Tell the builder what to generate and compile.** In `memorymigration/memory/builder.h`, after the `watched_files` declarations, add:

```c file:memorymigration/memory/builder.h
// ... existing extern declarations ...

typedef struct {
    const char *schema;
    const char *output_dir;
} FixtureSchema;

extern const FixtureSchema fixture_schemas[];
extern const size_t fixture_schema_count;
extern const char *const fixture_dll_commands[];
extern const size_t fixture_dll_command_count;

// ... existing build_command and the watch functions ...
```

In `memorymigration/memory/builder.c`, add path macros and a command macro to each branch of the existing `#ifdef _WIN32` block:

```c file:memorymigration/memory/builder.c
#ifdef _WIN32
// ... existing TESTS, LIBRARY, PLATFORM_SOURCE ...
#define SLASH "\\"
#define GENERATED "out\\generated\\"
#define FIXTURES "out\\fixtures\\"
#define OBJ ".obj"
/* Generated layout files are C11 (Lesson 13 uses _Alignof), so they compile apart from the C99 tests. */
#define FIXTURE_OBJECT(name, flags, source)                                \
    "cl /nologo /std:c11 /W4 /c -I memorymigration\\memory " flags         \
    " /Fo:" FIXTURES name OBJ " " source
#else
// ... existing TESTS, LIBRARY, PLATFORM_SOURCE ...
#define SLASH "/"
#define GENERATED "out/generated/"
#define FIXTURES "out/fixtures/"
#define OBJ ".o"
#define FIXTURE_OBJECT(name, flags, source)                                \
    "cc -std=c11 -Wall -Wextra -pedantic -c -I memorymigration/memory " flags \
    " -o " FIXTURES name OBJ " " source
#endif
```

`FIXTURE_OBJECT` builds one complete command line out of adjacent string literals, which C concatenates at compile time: `FIXTURE_OBJECT("generated_v1", "", TESTS "generated_v1.c")` becomes the single string `cc -std=c11 ... -c -I memorymigration/memory  -o out/fixtures/generated_v1.o memorymigration/memory_test/generated_v1.c`. The empty `flags` slot is for the `-I` and `-D` options §4.1's DLLs need. `cl` accepts `-I` as well as `/I` ([compiler options](https://learn.microsoft.com/en-us/cpp/build/reference/compiler-options)), so one spelling serves both branches.

Then make the test program link the two objects. Add `TEST_OBJECTS` above `test_compile_command` and append it after `TEST_SOURCES`:

```c file:memorymigration/memory/builder.c
// ... existing TEST_SOURCES ...

/* Built by build before the tests compile (see fixture_dll_commands). */
#define TEST_OBJECTS                \
    FIXTURES "generated_v1" OBJ,    \
    FIXTURES "generated_v2" OBJ

const char *const test_compile_command[] = {
    // ... existing compiler and flags ...
    TEST_SOURCES,
    TEST_OBJECTS
};
```

`TEST_OBJECTS` stays out of `TEST_SOURCES` on purpose: `watched_files` is built from `TEST_SOURCES`, and an object file is an output, not something you edit. Watch the files you **do** edit instead. Add a third list after `TEST_HEADERS` and include it in `watched_files`, skipping any template Lesson 13 already put in `TEST_HEADERS`:

```c file:memorymigration/memory/builder.c
// ... existing TEST_HEADERS ...

/* Generated from or compiled into fixtures, not into the test program. */
#define FIXTURE_FILES                               \
    TESTS "generated_v1.c",                         \
    TESTS "generated_v2.c",                         \
    TESTS "schemas" SLASH "player-v1.mem",          \
    TESTS "schemas" SLASH "player-v2.mem",          \
    LIBRARY "templates" SLASH "memory_layout_prefix.inc", \
    LIBRARY "templates" SLASH "memory_layout_suffix.inc"

const char *const watched_files[] = { TEST_SOURCES, TEST_HEADERS, FIXTURE_FILES };
// ... existing watched_file_count ...
```

`Watch.EveryWatchedFileExists` (Lesson 04 §6.4) checks this list, so add each file to it only once the file exists. Finally, the two lists `build` runs, before `build_command`:

```c file:memorymigration/memory/builder.c
// ... existing watched_files and watched_file_count ...

/* build generates each schema into its directory before running any fixture command. */
const FixtureSchema fixture_schemas[] = {
    { .schema = TESTS "schemas" SLASH "player-v1.mem", .output_dir = GENERATED "v1" },
    { .schema = TESTS "schemas" SLASH "player-v2.mem", .output_dir = GENERATED "v2" },
};
const size_t fixture_schema_count = sizeof(fixture_schemas) / sizeof(fixture_schemas[0]);

/* One complete command line per fixture; build runs them in order before compiling the tests. */
const char *const fixture_dll_commands[] = {
    FIXTURE_OBJECT("generated_v1", "", TESTS "generated_v1.c"),
    FIXTURE_OBJECT("generated_v2", "", TESTS "generated_v2.c"),
};
const size_t fixture_dll_command_count = sizeof(fixture_dll_commands) / sizeof(fixture_dll_commands[0]);

// ... existing build_command ...
```

The list is named for what fills most of it from §4.1 on; the first two entries are the generated objects. `player-v1.mem` and `player-v2.mem` are Lesson 13's fixtures. Everything under `out/` is disposable: delete `out/generated` or `out/fixtures` and the next `build` recreates it.

**Make `build` run them.** `build.c` already compiles the platform layer, `arena.c`, and `builder.c` into `build.exe` (Lesson 04 §3). Add the generator the same way, after `builder.c`. `generate_memory.c` calls the lexer, so include `lexer.c` before it; if the bootstrap link reports an undefined symbol from another library file your Lesson 13 generator uses, include that file here too. Skip any line Lesson 13 already added.

```c file:build.c
/* First, before any system header: posix.c defines feature-test macros. */
#ifdef _WIN32
#include "msvc.c"
#else
#include "posix.c"
#endif
#include "memorymigration/memory/arena.c"
#include "memorymigration/memory/builder.c"
#include "memorymigration/memory/lexer.c"
#include "memorymigration/memory/generate_memory.c"

// ... existing <stdio.h>, <string.h>, POLL_MS ...
```

Then add `build_fixtures` above `build_and_test`, give `build_and_test` the arena, and call `build_fixtures` first:

```c file:build.c
/* Generates the schemas, then runs every fixture command. Not unit-tested: glue over tested calls, like build_and_test. */
int build_fixtures(Arena *arena)
{
    Error err = {0};
    /* create_directory isn't recursive: out/ exists (build.bat, build.sh), so these two are one level down. */
    if (!create_directory(S(GENERATED), &err) || !create_directory(S(FIXTURES), &err)) {
        printf("build: %s\n", err.message);
        return 1;
    }
    for (size_t i = 0; i < fixture_schema_count; i += 1) {
        String output_dir = String_cstr(fixture_schemas[i].output_dir);
        /* A copy of the cursor: each schema reuses the same scratch bytes, nothing is kept. */
        Arena scratch = *arena;
        if (!create_directory(output_dir, &err) ||
            !generate_memory_file(&scratch, String_cstr(fixture_schemas[i].schema), output_dir, &err)) {
            printf("build: %s: %s\n", fixture_schemas[i].schema, err.message);
            return 1;
        }
    }
    for (size_t i = 0; i < fixture_dll_command_count; i += 1) {
        int exit_code = 0;
        if (!run_process(String_cstr(fixture_dll_commands[i]), &exit_code, &err)) {
            printf("build: %s\n", err.message);
            return 1;
        }
        if (exit_code != 0) {
            printf("build: fixture failed (exit code %d): %s\n", exit_code, fixture_dll_commands[i]);
            return 1;
        }
    }
    return 0;
}

int build_and_test(Arena *arena, String compile_command)
{
    Error err = {0};
    int exit_code = 0;

    if (build_fixtures(arena) != 0) {
        return 1;
    }
    // ... existing compile and run steps ...
}
```

Change the three callers to pass the arena: `build_and_test(arena, compile_command)` twice in `watch`, and `build_and_test(&arena, compile_command)` in `main`. In `main`, raise the commitment so one schema's parse tree and output text fit beside the command line:

```c file:build.c
int main(int argc, char **argv)
{
    Error err = {0};
    PlatformPages pages = {0};
    /* 1 MB: the command line, the timestamp arrays, and scratch for generating one schema at a time. */
    size_t bytes = 1u << 20;
    // ... existing reserve_pages, commit_pages, arena_init, build_command, and argv dispatch ...
}
```

Four decisions to notice:

- **The call assumes Lesson 13's `generate_memory_file(Arena *, String schema_path, String output_dir, Error *)`.** If your signature differs, keep its arguments and change only this call. Lesson 13's acceptance tests call the same function; this is the first caller outside the tests.
- **`Arena scratch = *arena;` per schema.** Generation needs scratch memory (the schema text, the tree, the emitted text), and nothing from it survives once the files are written. A copy of the cursor gives every schema the same bytes again, the frame-arena idea from Lesson 03 without a reset call. The `watch` loop's timestamp arrays sit below `arena->used`, so they're never overwritten.
- **`String_cstr`** (from `engine_string.h`) wraps a terminated C string in a `String`; the `S()` macro only takes literals.
- **A failed fixture stops the build** and prints the whole command line, so you can paste it into a terminal and read the compiler's errors on their own.

**Write the two files the objects come from.** Create `memorymigration/memory_test/generated_v1.c` and `generated_v2.c`. Use the snippet below for V1; for V2, change the three `_v1` aliases to `_v2` and include `v2`'s file.

```c file:memorymigration/memory_test/generated_v1.c
/* Link these as ordinary test functions, not DLL exports. */
#define ENGINE_LAYOUT_EXPORT
#define engine_api_version generated_version_v1
#define engine_get_layout_size generated_layout_size_v1
#define engine_get_layout generated_layout_v1
#include "../../out/generated/v1/memory_layout.inc"
```

The `#define`s rename the three exported functions before the include, so V1's and V2's copies can link into one executable. Two translation units keep the incompatible `Player` definitions apart. The include path is relative to the test file, like `../../platform.h`. Inside the generated file, `#include "memory.h"` finds the generated `memory.h` next to it first, because quoted includes search the including file's directory before any `-I` path; `layout_snapshot.h` comes from `-I memorymigration/memory`.

Append the test to `snapshot_test.c`. It plans and copies with the Lesson 07 functions, which is why the file includes `memory.h`. The four declarations are the renamed exports:

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing CaptureLayout tests ...

size_t ENGINE_CALL generated_layout_size_v1(void);
size_t ENGINE_CALL generated_layout_size_v2(void);
bool ENGINE_CALL generated_layout_v1(const void *block, uint64_t block_size,
                                     Arena *arena, EngineLayout *out, Error *err);
bool ENGINE_CALL generated_layout_v2(const void *block, uint64_t block_size,
                                     Arena *arena, EngineLayout *out, Error *err);

UTEST(GeneratedLayout, FileFixturesDriveTheSamePlanner)
{
    Arena *arena = test_arena_reset();
    EngineLayout source_layout = {0};
    EngineLayout destination_layout = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(capture_layout(generated_layout_size_v1, generated_layout_v1, NULL, 0,
                                   arena, &source_layout, &err), err.message);
    ASSERT_TRUE_MSG(capture_layout(generated_layout_size_v2, generated_layout_v2, NULL, 0,
                                   arena, &destination_layout, &err), err.message);
    ASSERT_EQ((uint32_t)1, source_layout.regions[0].field_count);
    ASSERT_EQ((uint32_t)2, destination_layout.regions[0].field_count);
    EXPECT_STREQ("hp", source_layout.regions[0].fields[0].name);
    EXPECT_STREQ("hp", destination_layout.regions[0].fields[1].name);
    /* The compiler measured these from the generated offsetof expressions. */
    EXPECT_EQ((uint64_t)0, source_layout.regions[0].fields[0].offset);
    EXPECT_EQ((uint64_t)sizeof(int32_t), destination_layout.regions[0].fields[1].offset);

    int32_t source_values[] = {37};
    int32_t destination_values[] = {12, 0};
    const MemoryBlock source = {
        .base = (unsigned char *)source_values, .capacity = sizeof(source_values),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)destination_values, .capacity = sizeof(destination_values),
    };
    CopyOp op = {0};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source_layout, &destination_layout, &op, 1, &count));
    ASSERT_EQ((size_t)1, count);
    ASSERT_TRUE(copy_field(&source, &destination, op));
    EXPECT_EQ(37, destination_values[1]);
    EXPECT_EQ(12, destination_values[0]);
}
```

Both captures carve from the same shared arena, one after the other: the second split starts after the first layout, so both stay readable until the next test resets the arena.

`build.c` and the lists changed, so run the bootstrap script. Expect no new output before the test run (generation and the object compiles are silent on success), then every test passing, `GeneratedLayout.FileFixturesDriveTheSamePlanner` among them. This is an **integration check** over code you already test-drove, so it should pass on the first run. Look in `out/generated/v2/` for `memory.h`, `engine_api.h`, and `memory_layout.inc`, and in `out/fixtures/` for the two objects.

- `build: memorymigration/memory_test/schemas/player-v1.mem: ...` comes from `generate_memory_file`; the rest of the line is its own error. A template it can't open usually means the template path inside the generator is relative to some other directory: `build` runs from the repository root.
- `build: fixture failed (exit code 1): cc ...`: copy the printed command, run it from the repository root, and read the compiler's error. `memory_layout.inc: No such file or directory` means generation wrote somewhere else; compare `output_dir` with the path in `generated_v1.c`.
- Undefined `generated_layout_v1` when the test program links: `TEST_OBJECTS` isn't in `test_compile_command`, or the rename `#define`s in `generated_v1.c` don't match the declarations in `snapshot_test.c`.
- `'_Alignof' is a C11 extension` from clang: a generated file reached a C99 compile. Only `FIXTURE_OBJECT` (and §4.1's DLL commands) may compile it; `generated_v1.c` must not be in `TEST_SOURCES`.

**Mutation check.** Swap the two field lines in `schemas/player-v2.mem` so `hp` comes first, and predict which assertions fail before you run `build` (it regenerates V2 and recompiles its object by itself).

> [!question]- Answer
> `fields[1].name` is now `"ammo"`, and `hp`'s offset is `0`. The plan copies `37` to offset `0`, so `destination_values[1]` stays `0` and `destination_values[0]` becomes `37`. Restore V2's order.

### 3.7 Refuse a live block the build can't describe

Lesson 13's template accepts `block` and `block_size` and ignores them. A host that passes a live block expects live offsets, and silently getting the aggregate's offsets back would migrate to the wrong bytes.

```c file:memorymigration/memory_test/snapshot_test.c
// ... existing GeneratedLayout test ...

UTEST(GeneratedLayout, RejectsALiveBlockWithoutAHook)
{
    int32_t block[1] = {0};
    Arena *arena = test_arena_reset();
    EngineLayout out = {0};
    Error err = {0};
    EXPECT_FALSE(generated_layout_v1(block, sizeof(block), arena, &out, &err));
    EXPECT_STREQ("this fixture only describes a fixed layout", err.message);
}
```

> [!failure] Red
> `generated_layout_v1` returns `true`.

> [!success] Green
> In `memorymigration/memory/templates/memory_layout_suffix.inc`, replace the two `(void)` lines in `engine_get_layout` with a refusal, after the `err == NULL` check. Run `build`: it regenerates V1 and V2 from the new template, rebuilds, and reruns.

```c file:memorymigration/memory/templates/memory_layout_suffix.inc
ENGINE_LAYOUT_EXPORT bool ENGINE_CALL engine_get_layout(
    const void *block, uint64_t block_size, Arena *arena, EngineLayout *out, Error *err)
{
    if (err == NULL) {
        return false;
    }
    const EngineLayout layout = fixed_layout();
    /* A live block asks for live offsets, which this build can't supply yet (§5 adds them). */
    if (block != NULL || block_size != 0) {
        return layout_error(err, "this fixture only describes a fixed layout");
    }
    return snapshot_layout(&layout, arena, out, err);
}
```

Every test so far runs in-process. Next, the same code crosses a real DLL boundary.

## 4. Load just one DLL

### 4.1 Build the fixture DLLs

Four small DLLs drive this section. Each is a source file in `memorymigration/memory_test/` that `build` compiles into `out/fixtures/`, next to §3.6's objects.

**Export through one macro.** Windows exports a function from a DLL only when it's marked `__declspec(dllexport)`. GCC and clang export every non-`static` function by default, but a later `-fvisibility=hidden` (common in release builds) would hide them, and `__attribute__((visibility("default")))` keeps them visible either way ([GCC visibility attribute](https://gcc.gnu.org/onlinedocs/gcc/Common-Attributes.html#index-visibility)). Put both behind one name in `memorymigration/memory/engine_api.h`, next to `ENGINE_CALL` (skip it if Lesson 13 added it already):

```c file:memorymigration/memory/engine_api.h
#ifdef _WIN32
#define ENGINE_CALL __cdecl
#define ENGINE_EXPORT __declspec(dllexport)
#else
#define ENGINE_CALL
#define ENGINE_EXPORT __attribute__((visibility("default")))
#endif
```

Then make it the template's default: near the top of `memory_layout_suffix.inc`, replace the `#ifdef _WIN32` block inside `#ifndef ENGINE_LAYOUT_EXPORT` with one line:

```c file:memorymigration/memory/templates/memory_layout_suffix.inc
#include "layout_snapshot.h"

#ifndef ENGINE_LAYOUT_EXPORT
#define ENGINE_LAYOUT_EXPORT ENGINE_EXPORT
#endif

// ... existing fixed_layout and the three exports ...
```

`generated_v1.c` still defines `ENGINE_LAYOUT_EXPORT` as nothing, so the objects in the test program export nothing.

**The fixtures.** `snapshot_fixture.c` is a whole engine for now: V1's generated tables plus the template's three exports.

```c file:memorymigration/memory_test/snapshot_fixture.c
#include "memory_layout.inc"
```

`abi_fixture.c` builds three broken modules from one file: version `1` (wrong ABI), version `2` with no layout exports, and no version at all.

```c file:memorymigration/memory_test/abi_fixture.c
#include "engine_api.h"

#ifdef FIXTURE_VERSION
/* Exports only the version, so a host check that trusts it would find no layout exports. */
ENGINE_EXPORT uint32_t ENGINE_CALL engine_api_version(void)
{
    return FIXTURE_VERSION;
}
#endif
/* Without FIXTURE_VERSION the module has no version at all; fixture_touch is its only export. */
```

`fixture_probe.c` is linked into **every** fixture. It's how §4.2's tests tell whether an unload really happened, on any platform:

```c file:memorymigration/memory_test/fixture_probe.c
#include "engine_api.h"

/* Lives in the DLL image: a freshly loaded image starts at zero again. */
static uint32_t touches;

/* Counts calls in this image, so a test can tell a fresh load from a module that never unloaded. */
ENGINE_EXPORT uint32_t ENGINE_CALL fixture_touch(void)
{
    touches += 1;
    return touches;
}
```

**The commands.** Add a DLL command macro to each branch of the `#ifdef _WIN32` block in `builder.c`, after `FIXTURE_OBJECT`:

```c file:memorymigration/memory/builder.c
#ifdef _WIN32
// ... existing macros through FIXTURE_OBJECT ...
#define FIXTURE_DLL(name, flags, sources)                                   \
    "cl /nologo /std:c11 /W4 /LD -I memorymigration\\memory " flags       \
    " /Fo:" FIXTURES " /Fe:" FIXTURES name ".dll " sources " " TESTS "fixture_probe.c"
#else
// ... existing macros through FIXTURE_OBJECT ...
#define FIXTURE_DLL(name, flags, sources)                                   \
    "cc -std=c11 -Wall -Wextra -pedantic -shared -fPIC -I memorymigration/memory " flags \
    " -o " FIXTURES name ".so " sources " " TESTS "fixture_probe.c"
#endif
```

`/LD` and `-shared` make a DLL or shared object instead of a program; `-fPIC` makes position-independent code, which a shared object needs because it can load at any address. They're C11 for the same reason as §3.6's objects: some of them include a generated layout. macOS's own extension is `.dylib`, but `dlopen` takes any path, so `.so` serves both POSIX systems. On Windows, `/Fo:out\fixtures\` (the trailing backslash makes it a directory) keeps each fixture's object files out of `out\`, where the test program's objects live; `cl /LD` also leaves a `.lib` and `.exp` beside each DLL, which nothing uses.

Then append the four DLLs to `fixture_dll_commands`, after the two objects, with a macro for the sources every layout-producing DLL needs:

```c file:memorymigration/memory/builder.c
/* The DLLs share the snapshot code: each one copies its own tables into the host's arena. */
#define WITH_SNAPSHOT LIBRARY "layout_snapshot.c " LIBRARY "arena.c"

const char *const fixture_dll_commands[] = {
    // ... existing generated_v1 and generated_v2 objects ...
    FIXTURE_DLL("snapshot_v1", "-I " GENERATED "v1", TESTS "snapshot_fixture.c " WITH_SNAPSHOT),
    FIXTURE_DLL("wrong_abi", "-D FIXTURE_VERSION=1u", TESTS "abi_fixture.c"),
    FIXTURE_DLL("no_layout", "-D FIXTURE_VERSION=2u", TESTS "abi_fixture.c"),
    FIXTURE_DLL("no_version", "", TESTS "abi_fixture.c"),
};
```

`-I out/generated/v1` makes `#include "memory_layout.inc"` find V1's generated file; `-I memorymigration/memory` (in the macro) finds `layout_snapshot.h` and `arena.h`. `layout_snapshot.c` and `arena.c` are compiled into the DLL because the template's exports call them: each DLL carries its own copy, and only the `Arena` **type** crosses the boundary. `cl` takes `-D` as well as `/D`, like `-I`.

Add the three new sources to `FIXTURE_FILES` so `build watch` rebuilds when you edit them:

```c file:memorymigration/memory/builder.c
#define FIXTURE_FILES                               \
    // ... existing generated_v1.c and generated_v2.c ...
    TESTS "fixture_probe.c",                        \
    TESTS "snapshot_fixture.c",                     \
    TESTS "abi_fixture.c",                          \
    // ... existing schemas and templates ...
```

Rerun the bootstrap script. The suite still passes, and `out/fixtures/` now holds `snapshot_v1`, `wrong_abi`, `no_layout`, and `no_version` (`.dll` or `.so`). `build` rebuilds every fixture on every run, so a DLL can never be older than the generated file it includes.

- `build: fixture failed (exit code 2): cl ...` or `exit code 1): cc ...`: paste the printed command into your terminal from the repository root and read the compiler's own error.
- `'engine_api.h' file not found` from `abi_fixture.c`: the `-I memorymigration/memory` in `FIXTURE_DLL` is missing or misspelled.

### 4.2 Add the library API to the platform layer

DLL loading is platform code, and Lesson 01 already gave it a boundary: [`platform.h`](../platform.h) declares `load_library`, and `msvc.c` implements it with `LoadLibraryA`. Nothing on POSIX has it yet, and both sides are missing two things the host needs: finding an export, and unloading. Declare them next to `load_library`:

```c file:platform.h
bool load_library(const char *name, PlatformLibrary *out, Error *err);
/* Any function pointer type; cast to the export's real signature before calling. */
typedef void (*LibrarySymbol)(void);
/* NULL if the library doesn't export name. */
LibrarySymbol library_symbol(PlatformLibrary *library, const char *name);
bool unload_library(PlatformLibrary *library, Error *err);
```

**Why return a function pointer, not `void *`?** ISO C has no conversion between object pointers (`void *`) and function pointers. `(VersionFn)some_void_pointer` compiles, but clang's `-pedantic` warns about it and MSVC's `/W4` reports C4152. Converting one function pointer type to another *is* allowed, as long as you call through the right type. So `library_symbol` returns a generic function pointer, and each caller casts it to the export's real signature. `GetProcAddress` already returns one (`FARPROC`); POSIX's `dlsym` returns `void *`, and `posix.c` converts it once, in the one place that knows the platform guarantees it works.

Add stubs at the end of `msvc.c`: `library_symbol` returns `NULL`; `unload_library` returns `true` and does nothing (cast the unused parameters to `void`). Add the same two stubs to `posix.c`, plus a `load_library` stub that fails the way Lesson 01's stubs did:

```c file:posix.c
bool load_library(const char *name, PlatformLibrary *out, Error *err)
{
    (void)name;
    (void)out;
    SET_ERROR(err, "load_library: not implemented");
    return false;
}
```

Create `memorymigration/memory_test/dll_test.c` and add it to `TEST_SOURCES`, directly before `PLATFORM_SOURCE`. Rerun the bootstrap script, since the list changed.

```c file:memorymigration/memory_test/dll_test.c
#include "utest.h"
#include "engine_api.h"
#include "../../platform.h"
#include "test_arena.h"
#include <stdint.h>
#include <string.h>

/* build writes every fixture here, and runs the tests from the repository root. */
#ifdef _WIN32
#define FIXTURE(name) "out\\fixtures\\" name ".dll"
#else
#define FIXTURE(name) "out/fixtures/" name ".so"
#endif

typedef uint32_t (ENGINE_CALL *TouchFn)(void);

/* Takes the test's own reference to path's image and touches it once. */
static bool HoldImage(const char *path, PlatformLibrary *probe)
{
    Error err = {0};
    if (!load_library(path, probe, &err)) {
        return false;
    }
    TouchFn touch = (TouchFn)library_symbol(probe, "fixture_touch");
    if (touch == NULL) {
        unload_library(probe, &err);
        return false;
    }
    touch();
    return true;
}

/* Drops the probe and loads path again. A fresh image (first touch) means no one else still held it. */
static bool ImageWasReleased(PlatformLibrary *probe, const char *path)
{
    Error err = {0};
    if (!unload_library(probe, &err)) {
        return false;
    }
    PlatformLibrary again = {0};
    if (!load_library(path, &again, &err)) {
        return false;
    }
    TouchFn touch = (TouchFn)library_symbol(&again, "fixture_touch");
    const bool fresh = touch != NULL && touch() == 1;
    unload_library(&again, &err);
    return fresh;
}
```

**How the probe observes an unload.** Loading a library that's already loaded doesn't load a second copy: the OS counts references to one image, and only the last unload unmaps it. The two helpers use that:

1. Before the code under test runs, `HoldImage` takes the test's **own** reference and calls `fixture_touch` once, so this image's counter reads 1.
2. The code under test loads and unloads (or forgets to).
3. `ImageWasReleased` drops the test's reference and loads the file again. If the code under test released its reference, nobody holds the image any more, the OS unmapped it, and the reload gets a **fresh** image whose counter starts at zero: `touch()` returns 1. If the code under test leaked its reference, the old image survived and `touch()` returns 2.

Two things fall out of this. First, it's the same code on every platform. `GetModuleHandleA` would answer "is it loaded?" on Windows only, and `dlopen` with `RTLD_NOLOAD` is a glibc and macOS extension, not POSIX. Second, it shows why engine state can't live in DLL globals: `touches` is a global, and it dies with the image. Everything that must survive a reload lives in host memory.

> [!warning] POSIX lets `dlclose` keep a library loaded
> The [POSIX `dlclose` page](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlclose.html) allows an implementation to keep an image after its last reference is gone. glibc keeps libraries that define certain unique symbols, and macOS keeps images that contain Objective-C or Swift metadata. These fixtures are plain C, and the probe tests pass on macOS and Windows. They weren't run on Linux: if a probe test fails there while the code is right, that's the reason.

The helpers return `bool` instead of asserting, because utest's `ASSERT_*` and `EXPECT_*` only work in a test body. Each test asserts on what they return.

### 4.3 `load_library`, `library_symbol`, and `unload_library`

```c file:memorymigration/memory_test/dll_test.c
// ... probe helpers ...

UTEST(Library, FindsAnExport)
{
    PlatformLibrary library = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(load_library(FIXTURE("snapshot_v1"), &library, &err), err.message);
    EXPECT_TRUE(library_symbol(&library, "engine_api_version") != NULL);
    EXPECT_TRUE_MSG(unload_library(&library, &err), err.message);
}
```

> [!failure] Red
> On POSIX, the `ASSERT` stops the test with `Message : load_library: not implemented`. On Windows, `load_library` already works, and `library_symbol(...) != NULL` fails.

> [!success] Green (POSIX `load_library`)
> Add `#include <dlfcn.h>` to `posix.c`'s system includes and replace the stub with [`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html):

```c file:posix.c
bool load_library(const char *name, PlatformLibrary *out, Error *err)
{
    /* RTLD_NOW: resolve every symbol now, not on first call. RTLD_LOCAL: two fixtures may export the same names. */
    void *handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        SET_ERROR(err, "load_library: dlopen(\"%s\") failed: %s", name, dlerror());
        return false;
    }
    out->kind = KIND_POSIX;
    out->native.posix_handle = handle;
    snprintf(out->name, sizeof(out->name), "%s", name);
    return true;
}
```

Rerun. POSIX now fails where Windows did: `library_symbol` returns `NULL`. `RTLD_NOW` makes a module with a missing dependency fail at load time, inside `load_library`'s error message, instead of crashing later on its first call. `RTLD_LOCAL` keeps one fixture's exports from satisfying another's lookups: every engine fixture exports the same names. `dlerror()` returns a description of the last failure, which on both glibc and macOS includes the path. On glibc older than 2.34, `dlopen` lives in a separate `libdl`, and both the bootstrap command and `test_compile_command` would need `-ldl` at the end; glibc 2.34 merged it into the C library ([glibc 2.34 release announcement](https://sourceware.org/pipermail/libc-alpha/2021-August/129718.html): "all functionality formerly implemented in the libraries libpthread, libdl, libutil, libanl has been integrated into libc"), and macOS never split it.

> [!success] Green (`library_symbol`)
> Ask the OS for the export. On Windows, that's [`GetProcAddress`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getprocaddress):

```c file:msvc.c
LibrarySymbol library_symbol(PlatformLibrary *library, const char *name)
{
    /* GetProcAddress returns FARPROC, a function pointer, so this cast stays function-to-function. */
    return (LibrarySymbol)GetProcAddress((HMODULE)library->native.win_module, name);
}
```

On POSIX, [`dlsym`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlsym.html) returns `void *`:

```c file:posix.c
LibrarySymbol library_symbol(PlatformLibrary *library, const char *name)
{
    void *address = dlsym(library->native.posix_handle, name);
    LibrarySymbol symbol;
    /* ISO C can't convert void * to a function pointer; POSIX requires them to match, so copy the bits. */
    memcpy(&symbol, &address, sizeof(symbol));
    return symbol;
}
```

The `memcpy` is the conversion the `dlsym` page itself relies on: POSIX requires a `void *` to be able to hold a function's address, so copying the bits is exact, and no compiler warns about a `memcpy`. `posix.c` already includes `<string.h>` for Lesson 01's `strerror`.

```c file:memorymigration/memory_test/dll_test.c
// ... existing Library tests ...

UTEST(Library, ReturnsNullForAMissingExport)
{
    PlatformLibrary library = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(load_library(FIXTURE("snapshot_v1"), &library, &err), err.message);
    EXPECT_TRUE(library_symbol(&library, "no_such_export") == NULL);
    EXPECT_TRUE_MSG(unload_library(&library, &err), err.message);
}

UTEST(Library, UnloadReleasesTheImage)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("snapshot_v1"), &probe));
    PlatformLibrary library = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(load_library(FIXTURE("snapshot_v1"), &library, &err), err.message);
    EXPECT_TRUE_MSG(unload_library(&library, &err), err.message);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("snapshot_v1")));
}
```

> [!failure] Red
> `ReturnsNullForAMissingExport` passes: both OS calls return null for a name the library doesn't export. `UnloadReleasesTheImage` fails at `ImageWasReleased`: the stub never unloads, so the reload finds the touched image and `touch()` returns 2.

> [!success] Green
> Call [`FreeLibrary`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-freelibrary) or [`dlclose`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlclose.html), report a failure the same way `load_library` does, and forget the handle. Rerun `Library.*`.

```c file:msvc.c
bool unload_library(PlatformLibrary *library, Error *err)
{
    if (!FreeLibrary((HMODULE)library->native.win_module)) {
        SET_ERROR(err, "unload_library: FreeLibrary(\"%s\") failed, err=%lu", library->name, GetLastError());
        return false;
    }
    library->native.win_module = NULL;
    return true;
}
```

```c file:posix.c
bool unload_library(PlatformLibrary *library, Error *err)
{
    if (dlclose(library->native.posix_handle) != 0) {
        SET_ERROR(err, "unload_library: dlclose(\"%s\") failed: %s", library->name, dlerror());
        return false;
    }
    library->native.posix_handle = NULL;
    return true;
}
```

Clearing the handle turns a second unload of the same library into an obvious failure instead of releasing someone else's reference. `ReturnsNullForAMissingExport` passed on its first run; for a mutation check, make `library_symbol` ignore `name` and look up `"engine_api_version"` instead, watch the test fail, and restore it.

**Checkpoint.** `'--filter=Library.*'` reports `[  PASSED  ] 3 tests.`

- `load_library: dlopen("out/fixtures/snapshot_v1.so") failed: ... no such file`: run the tests through `build`, which runs them from the repository root after building the fixtures. Running `out/memory_test` from another directory breaks every relative path.
- `LoadLibraryA("out\fixtures\snapshot_v1.dll") failed, err = 126` (`ERROR_MOD_NOT_FOUND`): Windows couldn't find the file, or a DLL it depends on. Check that `out\fixtures\` has it and that you ran through `build` from the repository root. Error 193 means a 32-bit/64-bit mismatch: use the x64 Native Tools prompt.

### 4.4 `engine_module_open`: trust exports only after checking them

![Opening a module: load the library, check engine_api_version equals 2, resolve both layout exports. For an instance, also resolve the state exports, then reserve, commit the state size, initialize, and capture the live layout. Every failure after load_library unloads the DLL before returning.](diagrams/14-engine-module.svg)

**Predict:** why check the version *before* resolving the layout exports, when both lookups are cheap? (A different version might export functions with the same names and different signatures. Calling one through the wrong function-pointer type is undefined behavior.)

Create `memorymigration/memory/engine_host.h` and `engine_host.c`. Add `engine_host.c` to `TEST_SOURCES` after `dll_test.c`, and `engine_host.h` to `TEST_HEADERS` after `layout_snapshot.h`. In `dll_test.c`, replace the `engine_api.h` and `../../platform.h` includes with `#include "engine_host.h"`, which brings in both. Rerun the bootstrap script.

```c file:memorymigration/memory/engine_host.h
#ifndef ENGINE_HOST_H
#define ENGINE_HOST_H

#include "memory.h"
#include "layout_snapshot.h"
/* Relative to this header, so it resolves from the tests and from build.c alike. */
#include "../../platform.h"

/* Address space per engine instance. Only the engine's reported state size is committed. */
#define ENGINE_RESERVE_BYTES (32ull << 30)

typedef uint32_t (ENGINE_CALL *VersionFn)(void);
typedef uint64_t (ENGINE_CALL *StateSizeFn)(void);
typedef bool (ENGINE_CALL *InitFn)(void *block, uint64_t block_size, Error *err);

typedef struct {
    PlatformLibrary library;
    bool is_open;
    LayoutSizeFn layout_size;
    LayoutFn layout;
} EngineModule;

typedef struct {
    EngineModule module;
    PlatformPages pages;   /* ENGINE_RESERVE_BYTES reserved; the state size committed */
    MemoryBlock block;     /* the engine's state: pages.base, state size bytes */
    EngineLayout layout;   /* captured into the caller's arena */
} EngineInstance;

bool engine_module_open(const char *path, EngineModule *out, Error *err);
bool engine_module_close(EngineModule *module, Error *err);
/* Unloads a module that failed a check and writes message to err. Always returns false. */
bool close_after_failure(EngineModule *module, Error *err, const char *message);
/* layout_arena must live as long as the instance's layout is used. */
bool engine_instance_open(const char *path, Arena *layout_arena, EngineInstance *out, Error *err);
bool engine_instance_close(EngineInstance *instance, Error *err);

#endif
```

`EngineInstance`, `ENGINE_RESERVE_BYTES`, and `engine_instance_*` are used in §5; declaring them now means the header is written once. Start `engine_host.c` with `#include "engine_host.h"` and stubs: `engine_module_open`, `close_after_failure`, and `engine_instance_open` return `false`; `engine_module_close` and `engine_instance_close` return `true`. Cast unused parameters to `void`.

```c file:memorymigration/memory_test/dll_test.c
// ... existing Library tests ...

UTEST(EngineModule, OpensAFixture)
{
    EngineModule module = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_module_open(FIXTURE("snapshot_v1"), &module, &err), err.message);
    EXPECT_TRUE(module.layout_size != NULL);
    EXPECT_TRUE(module.layout != NULL);
    EXPECT_TRUE_MSG(engine_module_close(&module, &err), err.message);
}
```

> [!failure] Red
> `engine_module_open` returns `false` with an empty message.

> [!success] Green
> Load the library and resolve the two layout exports. No checks yet.

```c file:memorymigration/memory/engine_host.c
bool engine_module_open(const char *path, EngineModule *out, Error *err)
{
    *out = (EngineModule){0};
    if (!load_library(path, &out->library, err)) {
        return false;
    }
    out->is_open = true;
    out->layout_size = (LayoutSizeFn)library_symbol(&out->library, "engine_get_layout_size");
    out->layout = (LayoutFn)library_symbol(&out->library, "engine_get_layout");
    return true;
}
```

The casts go from `LibrarySymbol` to the export's real type, function pointer to function pointer.

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineModule tests ...

UTEST(EngineModule, ReportsAMissingFile)
{
    EngineModule module = {0};
    Error err = {0};
    EXPECT_FALSE(engine_module_open(FIXTURE("no_such_module"), &module, &err));
    EXPECT_TRUE(strstr(err.message, "no_such_module") != NULL);
}
```

It passes: `load_library` already reports the failure and names the path, on both platforms. Mutation check: change the `return false;` under `load_library` in `engine_module_open` to `return true;` and watch `EXPECT_FALSE` fail. Restore it.

Every rejection after a successful load has to unload the module before it returns: a rejected module must not stay mapped. That's one job, so it's one public function:

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineModule tests ...

UTEST(EngineModule, CloseAfterFailureUnloadsAndReports)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("no_version"), &probe));
    EngineModule module = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(load_library(FIXTURE("no_version"), &module.library, &err), err.message);
    module.is_open = true;
    EXPECT_FALSE(close_after_failure(&module, &err, "check failed"));
    EXPECT_STREQ("check failed", err.message);
    EXPECT_FALSE(module.is_open);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("no_version")));
}
```

> [!failure] Red
> The stub returns `false`, but the message is empty, `is_open` is still `true`, and the image survives.

> [!success] Green
> Unload, mark the module closed, and report the check that failed:

```c file:memorymigration/memory/engine_host.c
bool close_after_failure(EngineModule *module, Error *err, const char *message)
{
    Error unload_err;
    /* The first problem is the useful one; a second error here would only hide it. */
    unload_library(&module->library, &unload_err);
    module->is_open = false;
    return layout_error(err, message);
}
```

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineModule tests ...

UTEST(EngineModule, RejectsAModuleWithoutAVersion)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("no_version"), &probe));
    EngineModule module = {0};
    Error err = {0};
    EXPECT_FALSE(engine_module_open(FIXTURE("no_version"), &module, &err));
    EXPECT_STREQ("missing or incompatible engine ABI", err.message);
    /* A rejected module must not stay loaded. */
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("no_version")));
}
```

> [!failure] Red
> The open succeeds: there's no message, and the module stays loaded.

> [!success] Green
> Look up the version right after loading, and refuse a module without one:

```c file:memorymigration/memory/engine_host.c
    out->is_open = true;
    VersionFn version = (VersionFn)library_symbol(&out->library, "engine_api_version");
    if (version == NULL) {
        return close_after_failure(out, err, "missing or incompatible engine ABI");
    }
    // ... keep resolving the layout exports ...
```

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineModule tests ...

UTEST(EngineModule, RejectsAnIncompatibleAbi)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("wrong_abi"), &probe));
    EngineModule module = {0};
    Error err = {0};
    EXPECT_FALSE(engine_module_open(FIXTURE("wrong_abi"), &module, &err));
    EXPECT_STREQ("missing or incompatible engine ABI", err.message);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("wrong_abi")));
}
```

> [!failure] Red
> `wrong_abi` has a version, so the open succeeds. Existence isn't compatibility.

> [!success] Green
> Call it, and compare:

```c file:memorymigration/memory/engine_host.c
    /* Check the version before trusting any other export's signature. */
    if (version == NULL || version() != ENGINE_API_VERSION) {
```

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineModule tests ...

UTEST(EngineModule, RejectsAModuleWithoutLayoutExports)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("no_layout"), &probe));
    EngineModule module = {0};
    Error err = {0};
    EXPECT_FALSE(engine_module_open(FIXTURE("no_layout"), &module, &err));
    EXPECT_STREQ("missing layout export", err.message);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("no_layout")));
}
```

> [!failure] Red
> `no_layout` passes the version check, and the open succeeds with two `NULL` function pointers.

> [!success] Green
> After resolving them, refuse a module missing either export:

```c file:memorymigration/memory/engine_host.c
    if (out->layout_size == NULL || out->layout == NULL) {
        return close_after_failure(out, err, "missing layout export");
    }
    return true;
```

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineModule tests ...

UTEST(EngineModule, CloseUnloadsTheModule)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("snapshot_v1"), &probe));
    EngineModule module = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_module_open(FIXTURE("snapshot_v1"), &module, &err), err.message);
    ASSERT_TRUE_MSG(engine_module_close(&module, &err), err.message);
    EXPECT_TRUE(module.layout == NULL);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("snapshot_v1")));
}
```

> [!failure] Red
> The stub close does nothing: the image survives and `layout` still points into it.

> [!success] Green
> Rerun `EngineModule.*` and `Library.*`.

```c file:memorymigration/memory/engine_host.c
bool engine_module_close(EngineModule *module, Error *err)
{
    if (!module->is_open) {
        return true;
    }
    if (!unload_library(&module->library, err)) {
        return false;
    }
    /* These pointed into the module; calling them now would jump into unmapped code. */
    module->is_open = false;
    module->layout_size = NULL;
    module->layout = NULL;
    return true;
}
```

The `is_open` check makes closing a closed module harmless, which §5's error paths rely on: they close whatever got opened, without tracking how far they got.

### 4.5 Prove a snapshot outlives its DLL

These two tests connect everything from §2–§4 across a real unload. They're integration checks over tested pieces, so expect them to pass on the first run.

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineModule tests ...

UTEST(DllSnapshot, NamesSurviveTheUnload)
{
    Arena *arena = test_arena_reset();
    EngineModule module = {0};
    EngineLayout layout = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_module_open(FIXTURE("snapshot_v1"), &module, &err), err.message);
    const bool captured = capture_layout(module.layout_size, module.layout, NULL, 0,
                                         arena, &layout, &err);
    Error close_err = {0};
    ASSERT_TRUE_MSG(engine_module_close(&module, &close_err), close_err.message);
    /* Everything below reads host memory only: the DLL is gone. */
    ASSERT_TRUE_MSG(captured, err.message);
    ASSERT_EQ((uint32_t)1, layout.region_count);
    EXPECT_STREQ("Player", layout.regions[0].name);
    EXPECT_STREQ("hp", layout.regions[0].fields[0].name);
}

UTEST(DllSnapshot, ErrorSurvivesTheUnload)
{
    EngineModule module = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_module_open(FIXTURE("snapshot_v1"), &module, &err), err.message);
    const size_t bytes = module.layout_size();
    unsigned char *buffer = arena_alloc(test_arena_reset(), bytes, 8);
    ASSERT_TRUE(buffer != NULL);
    Arena arena;
    /* One byte short of what the DLL asked for. */
    arena_init(&arena, buffer, bytes - 1);
    EngineLayout layout = { .block_size = 123 };
    const bool filled = module.layout(NULL, 0, &arena, &layout, &err);
    Error close_err = {0};
    EXPECT_TRUE_MSG(engine_module_close(&module, &close_err), close_err.message);
    EXPECT_FALSE(filled);
    EXPECT_EQ((size_t)0, arena.used);
    EXPECT_EQ((uint64_t)123, layout.block_size);
    EXPECT_STREQ("layout arena too small", err.message);
}
```

Run `'--filter=DllSnapshot.*'` and expect both to pass. `NamesSurviveTheUnload` carves the layout from the shared test arena, a host arena, so it outlives the module. `ErrorSurvivesTheUnload` calls the DLL's `engine_get_layout` directly with an arena one byte short, and checks that the failed fill published neither a cursor nor a layout. The error remains readable after the unload because `Error.message` is an array inside the test's own struct, and a separate `close_err` keeps the unload from overwriting it.

**Predict, then verify safely.** Temporarily make `snapshot_layout` shallow again (`*out = *layout; return true;` at the top). Run `build`, which rebuilds the test program and every DLL, and look **only** at `SnapshotLayout.OwnsEveryRowAndName`: its range checks fail while the original tables are still alive. `DllSnapshot.NamesSurviveTheUnload` reads pointers into an unloaded image in that build, which is undefined: it may crash, print garbage, or even pass. That's the point of testing ownership in-process, where the failure is a clean assertion. Restore the deep copy and rerun.

**Checkpoint.** The whole suite passes; `'--filter=EngineModule.*'` reports `[  PASSED  ] 7 tests.`

## 5. Give each DLL its own live block

A real engine keeps an index at the start of its block ([Lesson 08](08-memory-index-tutorial.md)) that says where each region lives, and that placement can differ between builds. The generated tables only know offsets *within* `Player`. The live layout combines the two: the region offset from this instance's index, and the field offsets from the table.

![V1's block: 8-byte index, one engine word, hp at 0x0C. V2's block: index, two engine words, ammo at 0x10, hp at 0x14. Migrating copies 4 bytes from 0x0C to 0x14.](diagrams/fixture-state.svg)

**Predict:** in V2, which number comes from `describe_live` and which from `fields_Player`? (16 from the index; 4 from `offsetof(Player, hp)`.)

### 5.1 The engine fixture

Create `memorymigration/memory_test/engine_fixture.c`. It plays the engine: it exports its state size, initializes its own block, and offers a test-only read through its own struct. Start **without** the live hook; §5.3 adds it when a test asks for it.

```c file:memorymigration/memory_test/engine_fixture.c
#include "memory_layout.inc"

/* Allow the final checkpoint to change placement without changing initialization. */
#ifndef ENGINE_WORDS
#ifdef PLAYER_HAS_AMMO
#define ENGINE_WORDS 2
#else
#define ENGINE_WORDS 1
#endif
#endif

/* The engine's private index: where Player lives in this build's block. */
typedef struct {
    size_t player_offset;
} FixtureIndex;

/* A larger engine array in V2 pushes Player further into the block. */
typedef struct {
    FixtureIndex index;
    int32_t engine[ENGINE_WORDS];
    Player player;
} FixtureState;

ENGINE_EXPORT uint64_t ENGINE_CALL engine_state_size(void)
{
    return sizeof(FixtureState);
}

ENGINE_EXPORT bool ENGINE_CALL engine_init(void *block, uint64_t size, Error *err)
{
    if (err == NULL) {
        return false;
    }
    if (block == NULL || size < sizeof(FixtureState)) {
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

/* Test-only export: reads state through this build's own struct, the engine's normal access path. */
ENGINE_EXPORT void ENGINE_CALL engine_read_values(const void *block, int32_t *hp, int32_t *ammo)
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

`engine_read_values` is how the tests check results through the engine's normal access path: V2's code reading V2's struct. The host never casts the block to `FixtureState`. The `(int32_t)` cast is for the bad candidate below, whose `hp` is a `uint32_t`.

Make the incompatible candidate: create `memorymigration/memory_test/schemas/player-bad.mem` by copying V2's schema and changing `i32 hp` to `u32 hp`:

```text file:memorymigration/memory_test/schemas/player-bad.mem
struct Player { i32 ammo u32 hp }
```

Then tell `build` about all of it in `builder.c`: one more schema, three more DLLs, and two more watched files.

```c file:memorymigration/memory/builder.c
// ... existing FIXTURE_FILES entries through abi_fixture.c ...
    TESTS "engine_fixture.c",                       \
    // ... existing schemas ...
    TESTS "schemas" SLASH "player-bad.mem",         \
    // ... existing templates ...

const FixtureSchema fixture_schemas[] = {
    // ... existing v1 and v2 ...
    { .schema = TESTS "schemas" SLASH "player-bad.mem", .output_dir = GENERATED "bad" },
};

const char *const fixture_dll_commands[] = {
    // ... existing objects and DLLs through no_version ...
    FIXTURE_DLL("engine_v1", "-I " GENERATED "v1", TESTS "engine_fixture.c " WITH_SNAPSHOT),
    FIXTURE_DLL("engine_v2", "-I " GENERATED "v2 -D PLAYER_HAS_AMMO", TESTS "engine_fixture.c " WITH_SNAPSHOT),
    FIXTURE_DLL("engine_bad", "-I " GENERATED "bad -D PLAYER_HAS_AMMO", TESTS "engine_fixture.c " WITH_SNAPSHOT),
};
```

`-D PLAYER_HAS_AMMO` with no value defines the name as `1`; the fixture only checks whether it exists. Rerun the bootstrap script; `out/fixtures/` gains `engine_v1`, `engine_v2`, and `engine_bad`.

Add the read helper to `dll_test.c`, after `ImageWasReleased`. It returns `false` instead of asserting, like the probe helpers:

```c file:memorymigration/memory_test/dll_test.c
// ... HoldImage and ImageWasReleased ...

typedef void (ENGINE_CALL *ReadFn)(const void *block, int32_t *hp, int32_t *ammo);

/* Calls the fixture's own read export: the engine's normal access path, not a host cast. */
static bool ReadValues(EngineInstance *instance, int32_t *hp, int32_t *ammo)
{
    ReadFn read = (ReadFn)library_symbol(&instance->module.library, "engine_read_values");
    if (read == NULL) {
        return false;
    }
    read(instance->block.base, hp, ammo);
    return true;
}
```

### 5.2 `engine_instance_open`: the host owns the block, the engine fills it

The block's bytes come from the platform layer, not `malloc`. The host **reserves** `ENGINE_RESERVE_BYTES` (32 GB) of address space per instance and **commits** only the state size the DLL reports. Reserving costs nothing but addresses; committing is what counts against the machine's commit limit, RAM plus page file ([Lesson 01](01-platform-layer-tutorial.md#Reserve,%20commit,%20touch) has the table). The reservation is room to grow: when a rebuilt engine needs more state, Lesson 18 commits a longer prefix of the same range, and the block's base address never moves. The pages also come back page-aligned, which covers the alignment of any struct the engine puts there.

The layout is different: it's metadata the **caller** decides the lifetime of, so the caller lends an arena for it (Lesson 03's rule: allocate from the arena that dies when the data should). The tests lend the shared test arena.

```c file:memorymigration/memory_test/dll_test.c
// ... existing DllSnapshot tests ...

UTEST(EngineInstance, InitializesTheBlock)
{
    Arena *arena = test_arena_reset();
    EngineInstance instance = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), arena, &instance, &err), err.message);
    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&instance, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_TRUE_MSG(engine_instance_close(&instance, &err), err.message);
}
```

> [!failure] Red
> The stub returns `false`.

> [!success] Green
> Open the module, resolve the state exports, reserve and commit what the engine asks for, and let it initialize. No layout capture yet, and `init`'s result is ignored for now: `RejectsAFailedInit` below makes it count.

```c file:memorymigration/memory/engine_host.c
bool engine_instance_open(const char *path, Arena *layout_arena, EngineInstance *out, Error *err)
{
    (void)layout_arena;
    *out = (EngineInstance){0};
    if (!engine_module_open(path, &out->module, err)) {
        return false;
    }
    StateSizeFn state_size = (StateSizeFn)library_symbol(&out->module.library, "engine_state_size");
    InitFn init = (InitFn)library_symbol(&out->module.library, "engine_init");
    /* Checked before its test: calling a NULL export would crash, not fail an assertion. */
    if (state_size == NULL || init == NULL) {
        return close_after_failure(&out->module, err, "missing state export");
    }
    const uint64_t bytes = state_size();
    Error close_err;
    /* Checked before its test: init would write into pages that aren't committed. */
    if (!reserve_pages(ENGINE_RESERVE_BYTES, &out->pages, err) ||
        !commit_pages(&out->pages, (size_t)bytes, err)) {
        engine_instance_close(out, &close_err);
        return false;
    }
    out->block = (MemoryBlock){ .base = out->pages.base, .capacity = (size_t)bytes };
    init(out->block.base, bytes, err);
    return true;
}
```

Two checks arrive before their tests, because their failing runs would crash instead of failing an assertion: calling a `NULL` export, and letting `init` write into reserved pages that were never committed (Lesson 01's warning). The tests below pin both. `(size_t)bytes` is exact on the 64-bit builds these lessons assume; a 32-bit port would need a range check first.

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineInstance tests ...

UTEST(EngineInstance, CloseUnloadsAndReleasesTheBlock)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("engine_v1"), &probe));
    Arena *arena = test_arena_reset();
    EngineInstance instance = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), arena, &instance, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&instance, &err), err.message);
    EXPECT_TRUE(instance.pages.base == NULL);
    EXPECT_TRUE(instance.block.base == NULL);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("engine_v1")));
}
```

> [!failure] Red
> The stub close leaves the module loaded and the pages reserved: all three checks fail.

> [!success] Green
> Release the pages even if the unload fails: the host owns them either way.

```c file:memorymigration/memory/engine_host.c
bool engine_instance_close(EngineInstance *instance, Error *err)
{
    const bool unloaded = engine_module_close(&instance->module, err);
    /* The host owns the pages whatever happened to the module. */
    release_pages(&instance->pages);
    instance->block = (MemoryBlock){0};
    /* The layout lives in the caller's arena; the instance just forgets it. */
    instance->layout = (EngineLayout){0};
    return unloaded;
}
```

`engine_instance_close` is safe on a half-opened instance, which is why every error path in `engine_instance_open` can call it: closing a closed module does nothing (§4.4), and `release_pages` on an empty `PlatformPages` asks the OS to free nothing, fails quietly, and leaves it empty.

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineInstance tests ...

UTEST(EngineInstance, RejectsAModuleWithoutState)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("snapshot_v1"), &probe));
    Arena *arena = test_arena_reset();
    EngineInstance instance = {0};
    Error err = {0};
    EXPECT_FALSE(engine_instance_open(FIXTURE("snapshot_v1"), arena, &instance, &err));
    EXPECT_STREQ("missing state export", err.message);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("snapshot_v1")));
}
```

It passes: `snapshot_v1` has the layout ABI but no state exports, and the early check unloads it. Mutation check: replace `close_after_failure(&out->module, err, "missing state export")` with `layout_error(err, "missing state export")`, which reports without unloading. `ImageWasReleased` fails. Restore it.

The remaining failures need engines that misbehave on purpose. Create `memorymigration/memory_test/state_fixture.c`: it has V1's layout ABI, a state size chosen at build time, and an `init` that always fails.

```c file:memorymigration/memory_test/state_fixture.c
#include "memory_layout.inc"

#ifndef FIXTURE_STATE_SIZE
#error Build with -D FIXTURE_STATE_SIZE=<n>
#endif

/* Reports the size the build chose, so a test can hand the host a bad one. */
ENGINE_EXPORT uint64_t ENGINE_CALL engine_state_size(void)
{
    return FIXTURE_STATE_SIZE;
}

/* Always refuses, so a test can watch the host clean up after a failed init. */
ENGINE_EXPORT bool ENGINE_CALL engine_init(void *block, uint64_t size, Error *err)
{
    (void)block;
    (void)size;
    return layout_error(err, "fixture init failed");
}
```

Add it to `FIXTURE_FILES` after `engine_fixture.c`, and three DLLs to the end of `fixture_dll_commands`. Rerun the bootstrap script.

```c file:memorymigration/memory/builder.c
const char *const fixture_dll_commands[] = {
    // ... existing entries through engine_bad ...
    FIXTURE_DLL("zero_state", "-I " GENERATED "v1 -D FIXTURE_STATE_SIZE=0", TESTS "state_fixture.c " WITH_SNAPSHOT),
    FIXTURE_DLL("init_fails", "-I " GENERATED "v1 -D FIXTURE_STATE_SIZE=4", TESTS "state_fixture.c " WITH_SNAPSHOT),
    /* 32 GiB + 1: one byte more than ENGINE_RESERVE_BYTES. */
    FIXTURE_DLL("huge_state", "-I " GENERATED "v1 -D FIXTURE_STATE_SIZE=34359738369", TESTS "state_fixture.c " WITH_SNAPSHOT),
};
```

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineInstance tests ...

UTEST(EngineInstance, RejectsAZeroStateSize)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("zero_state"), &probe));
    Arena *arena = test_arena_reset();
    EngineInstance instance = {0};
    Error err = {0};
    EXPECT_FALSE(engine_instance_open(FIXTURE("zero_state"), arena, &instance, &err));
    EXPECT_STREQ("invalid state size", err.message);
    /* Refused before anything was reserved. */
    EXPECT_TRUE(instance.pages.base == NULL);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("zero_state")));
}
```

> [!failure] Red
> All four checks fail. The open **succeeds**: `commit_pages(&pages, 0, ...)` has nothing to round up, so it returns `true` with nothing committed. `init` runs, fails with `"fixture init failed"` (which is the message you see), and is ignored. The instance holds a 32 GB reservation and a loaded module, with a block of zero usable bytes.

> [!success] Green
> Refuse a zero size right after asking for it, before reserving anything:

```c file:memorymigration/memory/engine_host.c
    const uint64_t bytes = state_size();
    /* Zero bytes is no state at all, and committing zero bytes succeeds with nothing usable. */
    if (bytes == 0) {
        return close_after_failure(&out->module, err, "invalid state size");
    }
```

The old Visual Studio version of this check guarded `malloc(0)`, which may return `NULL` or a unique pointer you can't write through. The page version has the same hole in a different place: a zero-byte commit "succeeds". Either way the answer is the same: zero is not a state size.

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineInstance tests ...

UTEST(EngineInstance, RejectsAStateLargerThanTheReservation)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("huge_state"), &probe));
    Arena *arena = test_arena_reset();
    EngineInstance instance = {0};
    Error err = {0};
    EXPECT_FALSE(engine_instance_open(FIXTURE("huge_state"), arena, &instance, &err));
    EXPECT_TRUE_MSG(strstr(err.message, "commit_pages") != NULL, err.message);
    EXPECT_TRUE(instance.pages.base == NULL);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("huge_state")));
}
```

It passes: it pins the commit check written early. Lesson 01's `commit_pages` refuses `commit_pages: 34359738369 bytes is past the 34359738368 reserved` before calling the OS, and the error path closes the instance. Mutation check: delete `engine_instance_close(out, &close_err);` from that branch. The message still matches, but `pages.base` is set and `ImageWasReleased` fails: the module and the reservation leaked. Restore it.

A state bigger than the reservation is the realistic failure. A failed **reserve** isn't: 32 GB of address space is always there on a 64-bit OS, so no fixture can make it fail. Prove the branch reports instead of crashing with a mutation: in `engine_instance_open`, pass `(size_t)1 << 62` to `reserve_pages` instead of `ENGINE_RESERVE_BYTES`. Every test that expects a successful open fails cleanly with the platform's message: `reserve_pages: mmap of 4611686018427387904 bytes failed: Cannot allocate memory` on macOS, `reserve_pages: VirtualAlloc of 4611686018427387904 bytes failed, err=87` on Windows. Nothing crashes, because `init` never runs. Restore it.

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineInstance tests ...

UTEST(EngineInstance, RejectsAFailedInit)
{
    PlatformLibrary probe = {0};
    ASSERT_TRUE(HoldImage(FIXTURE("init_fails"), &probe));
    Arena *arena = test_arena_reset();
    EngineInstance instance = {0};
    Error err = {0};
    EXPECT_FALSE(engine_instance_open(FIXTURE("init_fails"), arena, &instance, &err));
    EXPECT_STREQ("fixture init failed", err.message);
    EXPECT_TRUE(instance.pages.base == NULL);
    EXPECT_TRUE(ImageWasReleased(&probe, FIXTURE("init_fails")));
}
```

> [!failure] Red
> The message is right, because `init` wrote it, but the open succeeds, the pages stay reserved, and the module stays loaded.

> [!success] Green
> Check `init`'s result. Close everything on failure, with a separate `close_err` so the close doesn't overwrite `init`'s message. Rerun `EngineInstance.*`.

```c file:memorymigration/memory/engine_host.c
    out->block = (MemoryBlock){ .base = out->pages.base, .capacity = (size_t)bytes };
    /* init has already written err; close_err only keeps it from being overwritten. */
    if (!init(out->block.base, bytes, err)) {
        engine_instance_close(out, &close_err);
        return false;
    }
    return true;
```

### 5.3 Capture the live layout

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineInstance tests ...

UTEST(EngineInstance, CapturesTheLiveLayout)
{
    Arena *arena = test_arena_reset();
    EngineInstance instance = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), arena, &instance, &err), err.message);
    ASSERT_EQ((uint32_t)1, instance.layout.region_count);
    /* 64-bit V1: an 8-byte index, one 4-byte engine word, then Player. */
    EXPECT_EQ((uint64_t)12, instance.layout.regions[0].offset);
    EXPECT_EQ((uint64_t)instance.block.capacity, instance.layout.block_size);
    EXPECT_TRUE_MSG(engine_instance_close(&instance, &err), err.message);
}
```

> [!failure] Red
> `region_count` is `0`: the instance never asked for a layout.

After `init` succeeds, ask the DLL to describe this live block and capture the result into the caller's arena. Remove `(void)layout_arena;`, replace the `init` check, and run `build`:

```c file:memorymigration/memory/engine_host.c
    /* Each failure below has already written err; close_err only keeps it from being overwritten. */
    if (!init(out->block.base, bytes, err) ||
        !capture_layout(out->module.layout_size, out->module.layout,
                        out->block.base, bytes, layout_arena, &out->layout, err)) {
        engine_instance_close(out, &close_err);
        return false;
    }
    return true;
```

> [!failure] Red at the new boundary
> `CapturesTheLiveLayout` now fails at `engine_instance_open`, with `this fixture only describes a fixed layout`. The other tests that expect a successful open fail there too. That's §3.7's refusal working as designed: the host passed a live block, and the build can't describe one yet.

> [!success] Green
> Give the template a hook and the fixture an implementation. In `memory_layout_suffix.inc`, declare the hook before `fixed_layout`, and use it in `engine_get_layout`:

```c file:memorymigration/memory/templates/memory_layout_suffix.inc
#ifdef ENGINE_LIVE_LAYOUT
/* The engine defines this after the include: it swaps in the live region offset. */
static bool describe_live(const void *block, uint64_t block_size,
                          RegionLayout *region, EngineLayout *layout, Error *err);
#endif

// ... keep fixed_layout, engine_api_version, engine_get_layout_size ...

ENGINE_LAYOUT_EXPORT bool ENGINE_CALL engine_get_layout(
    const void *block, uint64_t block_size, Arena *arena, EngineLayout *out, Error *err)
{
    if (err == NULL) {
        return false;
    }
    EngineLayout layout = fixed_layout();
#ifdef ENGINE_LIVE_LAYOUT
    /* Declared here so it outlives the snapshot call: layout.regions may point at it. */
    RegionLayout live_region;
#endif
    if (block != NULL || block_size != 0) {
#ifdef ENGINE_LIVE_LAYOUT
        if (!describe_live(block, block_size, &live_region, &layout, err)) {
            return false;
        }
        layout.regions = &live_region;
#else
        return layout_error(err, "this fixture only describes a fixed layout");
#endif
    }
    return snapshot_layout(&layout, arena, out, err);
}
```

Then make `#define ENGINE_LIVE_LAYOUT` the first line of `engine_fixture.c` (before the include), and add an alignment probe and `describe_live` after `engine_init`:

```c file:memorymigration/memory_test/engine_fixture.c
/* C99 alignment probe: FixtureState's alignment is where it lands after one char. */
typedef struct {
    char c;
    FixtureState state;
} FixtureStateAlignProbe;

static bool describe_live(const void *block, uint64_t size, RegionLayout *region,
                          EngineLayout *layout, Error *err)
{
    if (block == NULL || size < sizeof(FixtureState)) {
        return layout_error(err, "invalid live state block");
    }
    const FixtureState *state = block;
    const size_t offset = state->index.player_offset;
    /* Trust the index only if a whole Player fits after the index and inside the block. */
    if (offset < sizeof(FixtureIndex) || offset > sizeof(FixtureState) - sizeof(Player)) {
        return layout_error(err, "Player offset outside live state");
    }
    /* Keep the generated field rows; take the region's placement from this instance. */
    *region = regions[0];
    region->offset = offset;
    layout->block_size = sizeof(FixtureState);
    layout->block_alignment = offsetof(FixtureStateAlignProbe, state);
    return true;
}
```

The fixture compiles as C11, so `_Alignof(FixtureState)` would work too; the probe keeps the code you write C99, the same trick as `REGION_ALIGN`. Run `build`: it regenerates every schema from the new template and rebuilds every DLL. `CapturesTheLiveLayout` now reports offset `12`, and `GeneratedLayout.RejectsALiveBlockWithoutAHook` still passes because `generated_v1.c` doesn't define `ENGINE_LIVE_LAYOUT`. `state_fixture.c` doesn't either; its instances never get as far as a capture.

**Why this works.** `snapshot_layout` copies whatever rows `layout.regions` points at, so `describe_live` only has to swap in one row with a different `offset`. The field rows inside it still point at the generated `fields_Player`, and the packer copies those too. `live_region` is declared outside the `if` because the snapshot call reads it after the `if` ends. One `live_region` covers this one-region fixture; a multi-region engine would fill an array of them.

**Checkpoint.** `'--filter=EngineInstance.*'` reports `[  PASSED  ] 7 tests.`

## 6. Diff the descriptions into a copy plan

### 6.1 `migrate_block`: plan, then copy everything or nothing

[Lesson 07](07-copy-plan-tutorial.md)'s `build_copy_plan` and `copy_field` do the real work. `migrate_block` puts them together and checks what the planner can't know: the backing blocks must be at least as big as their layouts claim. Pass valid layout and block descriptors, a live `Error`, and distinct, non-overlapping backing ranges, as in [Lesson 06](06-first-memory-migration-test.md). This is not an in-place migration API. Test it first with hand-written layouts and no DLLs.

Declare it in `memorymigration/memory/memory.h`, after `copy_field`, and add a stub to `memory.c` that returns `false`. The tests go at the end of `memorymigration/memory_test/memory_test.c`, after your Lesson 07 tests, so they can reuse `kV1Fields` and `kV2Fields`:

```c file:memorymigration/memory/memory.h
/* Plans with build_copy_plan and copies every matching field, or copies nothing. */
bool migrate_block(const EngineLayout *source_layout, const MemoryBlock *source,
                   const EngineLayout *destination_layout, const MemoryBlock *destination,
                   Error *err);
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing Lesson 07 tests, which define kV1Fields and kV2Fields ...

static const RegionLayout kV1Regions[] = {
    { .name = "Player", .field_count = 1, .offset = 0, .size = 4, .alignment = 4,
      .fields = kV1Fields },
};
static const EngineLayout kV1 = {
    .block_size = 4, .block_alignment = 4, .region_count = 1, .regions = kV1Regions,
};
static const RegionLayout kV2Regions[] = {
    { .name = "Player", .field_count = 2, .offset = 0, .size = 8, .alignment = 4,
      .fields = kV2Fields },
};
static const EngineLayout kV2 = {
    .block_size = 8, .block_alignment = 4, .region_count = 1, .regions = kV2Regions,
};

static MemoryBlock BlockOf(void *values, size_t bytes)
{
    const MemoryBlock block = { .base = (unsigned char *)values, .capacity = bytes };
    return block;
}

UTEST(MigrateBlock, CopiesAMatchingField)
{
    int32_t source_values[] = {37};
    int32_t destination_values[] = {12, 0};
    const MemoryBlock source = BlockOf(source_values, sizeof(source_values));
    const MemoryBlock destination = BlockOf(destination_values, sizeof(destination_values));
    Error err = {0};
    ASSERT_TRUE_MSG(migrate_block(&kV1, &source, &kV2, &destination, &err), err.message);
    EXPECT_EQ(37, destination_values[1]);
    EXPECT_EQ(12, destination_values[0]);
}
```

The blocks here are small stack arrays: each test's values are the whole point, and these lines show them at a glance. Nothing outlives the test, so the shared arena would add nothing.

> [!failure] Red
> The stub returns `false`.

> [!success] Green
> Fake it: copy four bytes from the start of the source to offset 4 of the destination.

```c file:memorymigration/memory/memory.c
bool migrate_block(const EngineLayout *source_layout, const MemoryBlock *source,
                   const EngineLayout *destination_layout, const MemoryBlock *destination,
                   Error *err)
{
    (void)source_layout;
    (void)destination_layout;
    (void)err;
    memcpy(destination->base + 4, source->base, 4);
    return true;
}
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing MigrateBlock tests ...

UTEST(MigrateBlock, AddsTheRegionOffset)
{
    /* Same fields as V2, but Player starts 8 bytes into a 16-byte block. */
    static const RegionLayout moved_regions[] = {
        { .name = "Player", .field_count = 2, .offset = 8, .size = 8, .alignment = 4,
          .fields = kV2Fields },
    };
    static const EngineLayout moved = {
        .block_size = 16, .block_alignment = 4, .region_count = 1, .regions = moved_regions,
    };
    int32_t source_values[] = {37};
    int32_t destination_values[] = {0, 0, 12, 0};
    const MemoryBlock source = BlockOf(source_values, sizeof(source_values));
    const MemoryBlock destination = BlockOf(destination_values, sizeof(destination_values));
    Error err = {0};
    ASSERT_TRUE_MSG(migrate_block(&kV1, &source, &moved, &destination, &err), err.message);
    EXPECT_EQ(37, destination_values[3]);
    EXPECT_EQ(12, destination_values[2]);
}
```

> [!failure] Red
> `37` lands at index 1, not index 3 (`Actual : 37 vs 0`): the fake ignores where `Player` starts.

> [!success] Green
> Plan, then copy each operation.

```c file:memorymigration/memory/memory.c
bool migrate_block(const EngineLayout *source_layout, const MemoryBlock *source,
                   const EngineLayout *destination_layout, const MemoryBlock *destination,
                   Error *err)
{
    (void)err;
    /* shortcut: 64 operations covers these fixtures; size the buffer from the layouts when schemas grow. */
    CopyOp ops[64];
    size_t count = 0;
    if (!build_copy_plan(source_layout, destination_layout, ops, 64, &count)) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!copy_field(source, destination, ops[i])) {
            return false;
        }
    }
    return true;
}
```

The 64 operations live on the stack, 64 small structs: a fixed bound that never allocates. When schemas grow past it, the planner refuses (Lesson 07's capacity check), so the shortcut fails loudly rather than truncating.

```c file:memorymigration/memory_test/memory_test.c
// ... existing MigrateBlock tests ...

UTEST(MigrateBlock, RejectsAKindChange)
{
    static const FieldLayout bad_fields[] = {
        { .name = "ammo", .kind = STORAGE_I32, .offset = 0, .size = 4, .alignment = 4 },
        { .name = "hp", .kind = STORAGE_U32, .offset = 4, .size = 4, .alignment = 4 },
    };
    static const RegionLayout bad_regions[] = {
        { .name = "Player", .field_count = 2, .offset = 0, .size = 8, .alignment = 4,
          .fields = bad_fields },
    };
    static const EngineLayout bad = {
        .block_size = 8, .block_alignment = 4, .region_count = 1, .regions = bad_regions,
    };
    int32_t source_values[] = {37};
    int32_t destination_values[] = {12, 0};
    const MemoryBlock source = BlockOf(source_values, sizeof(source_values));
    const MemoryBlock destination = BlockOf(destination_values, sizeof(destination_values));
    Error err = {0};
    EXPECT_FALSE(migrate_block(&kV1, &source, &bad, &destination, &err));
    EXPECT_STREQ("layouts are incompatible", err.message);
    EXPECT_EQ(0, destination_values[1]);
}
```

> [!failure] Red
> The planner refuses the `i32`-to-`u32` change, but `err.message` is empty.

> [!success] Green
> Remove `(void)err;` and report the refusal: `SET_ERROR(err, "%s", "layouts are incompatible");` before the `return false;` under `build_copy_plan`.

```c file:memorymigration/memory_test/memory_test.c
// ... existing MigrateBlock tests ...

UTEST(MigrateBlock, CopiesNothingIntoABlockSmallerThanItsLayout)
{
    /* V2 to V2 plans two copies. The destination's layout claims 8 bytes, but it has 4. */
    int32_t source_values[] = {99, 37};
    int32_t destination_values[] = {12};
    const MemoryBlock source = BlockOf(source_values, sizeof(source_values));
    const MemoryBlock destination = BlockOf(destination_values, sizeof(destination_values));
    Error err = {0};
    EXPECT_FALSE(migrate_block(&kV2, &source, &kV2, &destination, &err));
    EXPECT_STREQ("block smaller than its layout", err.message);
    EXPECT_EQ(12, destination_values[0]);
}
```

> [!failure] Red
> Two failures. The message is empty, and `destination_values[0]` is `99`: `ammo` was copied before `hp` ran out of room. A half-finished migration is worse than none.

> [!success] Green
> Check both blocks against their layouts **before** planning. Rerun `MigrateBlock.*`.

```c file:memorymigration/memory/memory.c
    /* A layout that claims more bytes than its block would let a planned copy run past it. */
    if (source_layout->block_size > source->capacity ||
        destination_layout->block_size > destination->capacity) {
        SET_ERROR(err, "%s", "block smaller than its layout");
        return false;
    }
    // ... keep the plan ...
    for (size_t i = 0; i < count; ++i) {
        /* Unreachable after the check above; kept so a planner bug can't fail silently. */
        if (!copy_field(source, destination, ops[i])) {
            SET_ERROR(err, "%s", "copy out of bounds");
            return false;
        }
    }
    return true;
```

**Why this is all-or-nothing.** The planner already checks that every region fits inside its layout's `block_size` and every field inside its region. Once `block_size <= capacity` holds for both blocks, every planned copy is in bounds, so no copy can fail partway. That's what makes the up-front check enough, and why the `"copy out of bounds"` branch has no test: no valid input reaches it. It stays so that a future planner bug reports instead of returning `true` with half the fields copied.

### 6.2 Migrate between two live DLLs

Every piece is tested. These three integration tests prove they connect across real modules. Add them to `dll_test.c`:

```c file:memorymigration/memory_test/dll_test.c
// ... existing EngineInstance tests ...

UTEST(DllMigration, MigratesHpIntoV2)
{
    Arena *arena = test_arena_reset();
    EngineInstance v1 = {0};
    EngineInstance v2 = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), arena, &v1, &err), err.message);
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v2"), arena, &v2, &err), err.message);
    EXPECT_TRUE_MSG(migrate_block(&v1.layout, &v1.block, &v2.layout, &v2.block, &err), err.message);
    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&v2, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_EQ(12, ammo);
    EXPECT_TRUE_MSG(engine_instance_close(&v2, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&v1, &err), err.message);
}

UTEST(DllMigration, MigratesAfterTheSourceUnloads)
{
    Arena *arena = test_arena_reset();
    EngineInstance v1 = {0};
    EngineInstance v2 = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), arena, &v1, &err), err.message);
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v2"), arena, &v2, &err), err.message);
    /* V1's code is gone; its layout (in the test arena) and its block (in host pages) remain. */
    EXPECT_TRUE_MSG(engine_module_close(&v1.module, &err), err.message);
    EXPECT_TRUE_MSG(migrate_block(&v1.layout, &v1.block, &v2.layout, &v2.block, &err), err.message);
    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&v2, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_EQ(12, ammo);
    EXPECT_TRUE_MSG(engine_instance_close(&v2, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&v1, &err), err.message);
}

UTEST(DllMigration, RejectsTheBadCandidateAndKeepsV1)
{
    Arena *arena = test_arena_reset();
    EngineInstance v1 = {0};
    EngineInstance bad = {0};
    Error err = {0};
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_v1"), arena, &v1, &err), err.message);
    ASSERT_TRUE_MSG(engine_instance_open(FIXTURE("engine_bad"), arena, &bad, &err), err.message);
    EXPECT_FALSE(migrate_block(&v1.layout, &v1.block, &bad.layout, &bad.block, &err));
    EXPECT_STREQ("layouts are incompatible", err.message);
    int32_t hp = 0;
    int32_t ammo = 0;
    EXPECT_TRUE(ReadValues(&v1, &hp, &ammo));
    EXPECT_EQ(37, hp);
    EXPECT_TRUE(ReadValues(&bad, &hp, &ammo));
    EXPECT_EQ(0, hp);
    EXPECT_EQ(12, ammo);
    EXPECT_TRUE_MSG(engine_instance_close(&bad, &err), err.message);
    EXPECT_TRUE_MSG(engine_instance_close(&v1, &err), err.message);
}
```

An `ASSERT` that stops a test early skips its closes. Within this test program that leaks a module and a reservation until the process exits, which is harmless here and only happens on a run that's already red. `MigratesAfterTheSourceUnloads` closes V1's module early and V1's instance again at the end; the second close only releases the pages, because closing a closed module does nothing.

Run `'--filter=DllMigration.*'` and expect `[  PASSED  ] 3 tests.`: V2 reads `hp = 37` and `ammo = 12` through its own code; planning works after V1's code is gone; and the `u32` candidate is refused while V1 still reads `37`. If an open fails, read the reported path and error first. If a fixed-layout refusal appears, `engine_fixture.c` is missing its `#define ENGINE_LIVE_LAYOUT` line, or the template change from §5.3 didn't happen.

**Predict, then verify.** In `builder.c`, add `-D ENGINE_WORDS=1` to the `engine_v2` flags (keep `-D PLAYER_HAS_AMMO` so V2 still initializes `ammo` to `12`) and rerun the bootstrap script. What destination offset should the planner use now? Check in a debugger ([Lesson 00 §6](00-bootstrap-tutorial.md#6.%20Debug%20without%20Visual%20Studio)): break on `copy_field` and print `op.dest_offset` while `DllMigration.MigratesHpIntoV2` runs. With lldb: `lldb out/memory_test -- '--filter=DllMigration.MigratesHpIntoV2'`, then `b copy_field`, `run`, `p op.dest_offset`. On Windows, `raddbg out\memory_test.exe --filter=DllMigration.MigratesHpIntoV2` and a breakpoint on `copy_field`.

> [!question]- Answer
> V2's `Player` now starts at block byte `12` (`0x0C`), like V1's. Add the unchanged `hp` field offset of `4` bytes: the destination is block byte `16` (`0x10`), not byte `20` (`0x14`). The test still passes with `hp = 37` and `ammo = 12`. Remove the flag, rerun the bootstrap script, and rerun `DllMigration.*`.

**Keep rollback separate from snapshot lifetime.** `MigratesAfterTheSourceUnloads` proves the metadata and state bytes outlive V1's code. It doesn't make a failed migration recoverable on its own: once V1's code is unloaded, nothing can run V1 again. For a transactional reload, keep V1 loaded while preparing and testing V2. On failure, close only V2's instance; on success, switch the active `(module, block)` pair, then close V1. `RejectsTheBadCandidateAndKeepsV1` is that rule in miniature.

## What you proved

- **Measuring and copying are one code path.** `arena_push` works in offsets, so a `NULL`-based arena counts exactly the bytes a real one fills, and `PackLayout.MeasuresWhatItFills` keeps the two from drifting.
- **A layout snapshot owns every byte it points at.** Rows and names land in a host arena; `DllSnapshot.*` reads them after the DLL is gone.
- **`build` produces every fixture**: it generates three schemas in-process, compiles the generated layouts as C11 objects, and builds ten DLLs before it compiles the tests. Nothing is typed by hand, and nothing can be stale.
- **The platform layer loads, inspects, and unloads libraries** on Windows and POSIX, and a platform-neutral probe proves an unload really released the image.
- **The engine's state lives in host pages**: 32 GB reserved per instance, the reported size committed, zero sizes and oversized states refused, and every failure leaving nothing loaded or reserved.
- **A one-shot migration copies `hp` across two real builds**, or refuses an incompatible candidate without touching the source.

It doesn't prove a live reload loop. Each `engine_instance_open` reserves its **own** 32 GB, and the migration copies between two blocks. [Lesson 18](18-reload-pipeline-tutorial.md) keeps one reservation instead: it snapshots V1's layout and state bytes into a reload arena, commits V2's size in the same range, lets V2's `engine_init` rewrite the block in place, and copies the planned fields from the snapshot. That changes `engine_instance_open`'s job, not `capture_layout`, `migrate_block`, or the library calls under them. [Lesson 17](17-builder-tutorial.md) makes `build` produce real engine DLLs the way it produces these fixtures.

**Predict, then check.** Delete `out/fixtures/` and run only the compiled test program, `out/memory_test`, without `build`. Which tests fail, and with what message? (Every test that loads a fixture fails at its first load, and the `*_MSG` ones print `load_library`'s message naming the missing path; the in-process tests still pass. That's why `build` always runs the fixture commands first.) Then run `build` once to restore them.

Next: [15 · Array migration](15-array-migration-tutorial.md).

## Sources and further reading

- Microsoft, [Using Run-Time Dynamic Linking](https://learn.microsoft.com/en-us/windows/win32/dlls/using-run-time-dynamic-linking), and the [`LoadLibraryA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibrarya), [`GetProcAddress`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getprocaddress), and [`FreeLibrary`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-freelibrary) references: reference counting and when an image unloads.
- POSIX.1-2024, [`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html), [`dlsym`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlsym.html), and [`dlclose`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlclose.html): `RTLD_NOW`, `RTLD_LOCAL`, the `void *`-to-function-pointer rule, and why an image may stay loaded.
- GNU C Library, [2.34 release announcement](https://sourceware.org/pipermail/libc-alpha/2021-August/129718.html): `libdl` merged into `libc`, so `-ldl` is no longer needed.
- Microsoft, [`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc): reserve versus commit, the distinction §5.2 builds on.
- Microsoft, [MSVC compiler options](https://learn.microsoft.com/en-us/cpp/build/reference/compiler-options): `cl` accepts options with `-` as well as `/`.
