# 06 · Migrate opaque engine memory between two DLL builds

> [!info] What you'll accomplish
> 📏 **Measure** a layout snapshot with the same code that copies it, by teaching the arena to work in offsets.
>
> 🔗 **Load** a DLL through the platform layer, capture its layout into host memory, and read it after the DLL unloads.
>
> ➡️ **Migrate** `hp` between two live DLL blocks, and reject an incompatible candidate without touching the source.

Finish [the copy planner](01a-copy-plan-tutorial.md), [live region placement](02a-live-layout-tutorial.md), [arena allocation](03-arena-tutorial.md), and [the generator](05-c-codegen-tutorial.md) through its §6 acceptance commands. Use the x64 Native Tools Command Prompt for command-line builds and the `memory_tests` Google Test project for every checkpoint.

**Where this fits in migration.** Step 05 generates each build's private `memory.h` and a `memory_layout.inc` whose tables the compiler measures. Nothing has compiled those tables yet, and nothing has loaded a DLL. This lesson does both, in two halves:

1. **In-process (§2–§3).** The arena learns to measure. A snapshot library copies a layout's rows and names into a host arena. The generated tables are compiled into the test executable and checked. No DLL is involved, so every function is a plain unit test.
2. **Across a DLL boundary (§4–§6).** The platform layer loads a DLL and finds its exports. The host captures each build's layout and state, unloads the source, and migrates.

![Runtime handoff: both DLLs fill host-owned metadata arenas. The host combines region and field offsets, then copies four state bytes from offset 12 in V1 to offset 20 in V2.](diagrams/dll-snapshot-migration.svg)

**How every checkpoint works.** Every function with logic in it is public and gets its own tests. You write a test, add a stub so it compiles, watch an assertion fail, pass it with the simplest code (often a hard-coded value), then write the next test that breaks the shortcut. When a test passes on its first run, you break the code on purpose to prove the test can fail. If a check has to come before its test because the failing run would crash, the lesson says so and pins the check right after.

> [!tip] If you worked through an earlier version of this lesson
> It used `layout_snapshot.inc`, `layout_capture.h`, and a `BuildSnapshotDll` helper that ran `cl` from inside a test. This version replaces all three: the snapshot code is a normal library source with its own tests, the DLLs are built by commands you run, and the host code lives in `engine_host.c`.

Here is every file the lesson touches:

| File | What it holds | Compiled into |
| --- | --- | --- |
| `memorymigration/memory/arena.c` | `arena_push` (new), `arena_alloc` | `memory.lib`, each fixture DLL |
| `memorymigration/memory/layout_snapshot.h/.c` (new) | copy a layout into an arena; `capture_layout` | `memory.lib`, each fixture DLL |
| `memorymigration/memory/memory.c` | `migrate_block` (new) | `memory.lib` |
| `memorymigration/memory/engine_host.h/.c` (new) | open and close modules and instances | `memory.lib` |
| `platform.h`, `msvc.c` (repository root) | `library_symbol`, `unload_library` (new) | `devenv.exe`; `memory_tests` through `platform_msvc.c` |
| `memorymigration/memory/templates/memory_layout_suffix.inc` | the exported functions every generated layout gets | each generated `memory_layout.inc` |
| `memorymigration/memory_test/*_fixture.c` (new) | DLL sources | `cl /LD` commands |
| `memorymigration/memory_test/*_test.cpp` | the tests | `memory_tests` |

## 1. Give the host and DLL a small, stable API

The host and every engine build share `engine_api.h` from [Step 05 §5](05-c-codegen-tutorial.md#5.%20Emit%20the%20tables%20and%20shared%20API) (`ENGINE_API_VERSION 2u`). The generated `memory.h` stays private to each build. The checked-in [`error.h`](../error.h) has inline message storage, so an `Error` stays readable after the DLL that wrote it unloads.

The protocol has two calls. `engine_get_layout_size()` returns how many bytes a full copy of the layout needs. The host allocates that much, then calls `engine_get_layout(block, block_size, &arena, &layout, &err)`, and the DLL copies its rows and names into the host's arena. On `false`, read `err.message`, not `layout`. **State size and snapshot size are separate byte counts**: the state block holds `hp`; the snapshot arena holds the description of where `hp` is.

Why copy at all? A layout is mostly pointers: `regions` points at rows, rows point at names and field rows. If the DLL hands back its own static tables, every pointer still aims into the DLL's image. [`FreeLibrary`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-freelibrary) unmaps that image when its reference count reaches zero, and the host is left holding addresses that point at nothing.

![Left: a shallow copy's regions pointer leads into the DLL image, unmapped after FreeLibrary. Right: a deep copy's pointers all lead into a host arena.](diagrams/snapshot-ownership.svg)

**Predict:** in the left panel, how many separate pointers would the host have to fix to own the data? (One `regions`, one `name` per region, one `fields` per region, one `name` per field. The packer in §3 rewrites every one of them.)

## 2. Teach the arena to measure

The DLL has to answer "how many bytes do you need?" before any memory exists. The reliable way is to run the very code that will copy, but without writing anything, and count. If measuring and copying are two different functions, one day they'll disagree by a padding byte.

Your `arena_alloc` can't do that. It computes `arena->base + arena->used`, a pointer, and there's no base to add to when you're only counting. So split it in two:

- `arena_push(arena, size, alignment, &offset)`: pure offset arithmetic. It decides where the next slice starts, checks it fits, advances `used`, and reports the **offset**. It never forms a pointer, so it works with `base == NULL`.
- `arena_alloc(arena, size, alignment)`: calls `arena_push`, then turns the offset into a pointer.

A **measuring arena** is just `arena_init(&counter, NULL, SIZE_MAX)`: no memory, unlimited room. After a dry run, `counter.used` is the answer.

![Three byte grids. A measuring arena (NULL base) and a filling arena (8-aligned base) place a 3-byte slice at offset 0 and an 8-byte, 8-aligned slice at offset 8. An arena whose base is one past an aligned address places a 4-aligned slice at offset 3.](diagrams/arena-push.svg)

**Predict:** rows A and B get identical offsets. What has to be true about the filling arena's base for that to hold? (Row C answers it.)

Declare the new function in `memorymigration/memory/arena.h`, between `arena_init` and `arena_alloc`. Add `#include <stdbool.h>` next to `<stddef.h>`. While you're in the header, rename the `I` parameter of `arena_alloc` to `size` so it matches the definition.

```c file:memorymigration/memory/arena.h
// ... (arena_init above)
/* Reserves size bytes at the next alignment boundary and reports their offset from base.
   Forms no pointer, so it also works on a measuring arena whose base is NULL. */
bool arena_push(Arena *arena, size_t size, size_t alignment, size_t *offset);
void *arena_alloc(Arena *arena, size_t size, size_t alignment);
```

Add a stub to `arena.c` that casts its parameters to `void` and returns `false`. The tests go in `memorymigration/memory_test/arena_test.cpp`, after your existing `Arena` tests.

### 2.1 The first slice starts at offset 0

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing Arena tests)

TEST(ArenaPush, ReturnsTheFirstOffset)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 4, 4, &offset));
    EXPECT_EQ(0u, offset);
    EXPECT_EQ(4u, arena.used);
}
```

> [!failure] Red
> `arena_push` returns `false`.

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

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing ArenaPush tests)

TEST(ArenaPush, PlacesEachSliceAfterThePreviousOne)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    size_t first = 99, second = 99;
    ASSERT_TRUE(arena_push(&arena, 4, 1, &first));
    ASSERT_TRUE(arena_push(&arena, 2, 1, &second));
    EXPECT_EQ(4u, second);
    EXPECT_EQ(6u, arena.used);
}
```

> [!failure] Red
> The second offset is `0` and `used` is `4`.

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

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing ArenaPush tests)

TEST(ArenaPush, PadsToTheAlignment)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 3, 1, &offset));
    ASSERT_TRUE(arena_push(&arena, 8, 8, &offset));
    EXPECT_EQ(8u, offset);
    EXPECT_EQ(16u, arena.used);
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

Padding the *offset* is only right when `base` itself is aligned. Your `arena_alloc` aligned the real address, and that's what the CPU cares about.

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing ArenaPush tests)

TEST(ArenaPush, AlignsTheAddressNotJustTheOffset)
{
    alignas(8) unsigned char bytes[16];
    Arena arena;
    /* One byte past an 8-aligned address: offset 0 is not 4-aligned here. */
    arena_init(&arena, bytes + 1, 15);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 4, 4, &offset));
    EXPECT_EQ(3u, offset);
    EXPECT_EQ(0u, (uintptr_t)(arena.base + offset) % 4);
}
```

> [!failure] Red
> Offset `0`: `used % 4` is `0`, but the address `bytes + 1` isn't 4-aligned.

> [!success] Green
> Compute the remainder from the address. Add `#include <stdint.h>` to `arena.c` for `uintptr_t`.

```c file:memorymigration/memory/arena.c
    // ... (keep the alignment == 0 guard)
    /* Integer math, not pointer math: valid even when base is NULL, which counts as address 0. */
    const uintptr_t cursor_address = (uintptr_t)arena->base + arena->used;
    const size_t remainder = cursor_address % alignment;
    // ... (keep the padding and the two assignments)
```

**Why this works for measuring too.** With `base == NULL`, `(uintptr_t)arena->base` is `0` on every platform this engine targets (strictly, C leaves the integer value of a null pointer to the implementation). Address 0 is aligned for everything, so the measuring arena pads exactly like a filling arena whose base is aligned for the largest alignment it's asked for. That's rows A and B of the diagram. §3 checks the filling arena's alignment before relying on it.

### 2.5 Refuse a slice that doesn't fit

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing ArenaPush tests)

TEST(ArenaPush, RefusesASliceThatDoesNotFit)
{
    Arena arena;
    arena_init(&arena, NULL, 8);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 6, 1, &offset));
    offset = 99;
    EXPECT_FALSE(arena_push(&arena, 4, 1, &offset));
    EXPECT_EQ(6u, arena.used);
    EXPECT_EQ(99u, offset);
}
```

> [!failure] Red
> The push succeeds and `used` becomes `10` in an 8-byte arena.

> [!success] Green
> Check the size against what's left, before writing `*offset` or `used`.

```c file:memorymigration/memory/arena.c
    // ... (keep the guard, the address, and the padding)
    const size_t bytes_remaining = arena->capacity - arena->used;
    if (size > bytes_remaining) {
        return false;
    }
    *offset = arena->used + padding;
    arena->used = *offset + size;
    return true;
```

### 2.6 Refuse padding that doesn't fit

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing ArenaPush tests)

TEST(ArenaPush, RefusesPaddingThatDoesNotFit)
{
    Arena arena;
    arena_init(&arena, NULL, 6);
    size_t offset = 99;
    ASSERT_TRUE(arena_push(&arena, 5, 1, &offset));
    /* One byte is left, but reaching offset 8 takes three bytes of padding first. */
    EXPECT_FALSE(arena_push(&arena, 1, 8, &offset));
    EXPECT_EQ(5u, arena.used);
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

**Why two checks and not `padding + size > bytes_remaining`?** Both are unsigned. `padding + size` can wrap around to a small number when `size` is huge, and then the check passes. Checking `padding` first makes `bytes_remaining - padding` safe, and comparing `size` against it can't overflow.

### 2.7 Refuse an empty slice

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing ArenaPush tests)

TEST(ArenaPush, RefusesAnEmptySlice)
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
> Add `if (size == 0) { return false; }` as the first check. A zero-size slice would get the same offset as the next real one, so two different things would appear to live at one address. Your `arena_alloc` already refused it, and so does the new version.

### 2.8 Refuse an alignment that isn't a power of two

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing ArenaPush tests)

TEST(ArenaPush, RefusesAnAlignmentThatIsNotAPowerOfTwo)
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
> Move your existing power-of-two check from `arena_alloc` into `arena_push`, right after the `alignment == 0` guard. Every alignment C can produce is a power of two ([C11 §6.2.8](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf)); `6` can only be a mistake. Rerun `ArenaPush.*`.

### 2.9 Make `arena_alloc` use `arena_push`

```c file:memorymigration/memory_test/arena_test.cpp
// ... (your existing ArenaPush tests)

TEST(ArenaAlloc, ReturnsNullForAMeasuringArena)
{
    Arena arena;
    arena_init(&arena, NULL, 64);
    EXPECT_EQ(nullptr, arena_alloc(&arena, 4, 4));
    EXPECT_EQ(0u, arena.used);
}
```

> [!failure] Red
> The old `arena_alloc` returns `NULL + 0`, which compares equal to `nullptr`, but it still advances `used` to `4`. (Strictly, adding to a null pointer is undefined in C. It's harmless on MSVC, and it's exactly the pointer math the new version stops doing.)

> [!success] Green
> Replace the body of `arena_alloc`. Rerun **all** `Arena*` tests: your three original `Arena` tests are the safety net for this refactor.

Here is the whole of `memorymigration/memory/arena.c` at this point. Compare it with yours line by line. It also drops the unused `<stdarg.h>` and the `signed char *` that MSVC warned about (C4057).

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
```

## 3. Return a layout from inside the DLL

The snapshot code runs **inside each DLL**: the DLL knows its private tables and copies them into the arena the host lends it. It's also ordinary portable C, so it goes in `memory.lib` too, where the tests can call it directly. Compiling the same `.c` file into both is deliberate: the library and the DLLs can't drift apart.

Create `memorymigration/memory/layout_snapshot.h` and `layout_snapshot.c`, and add both to the `memory` project (**Add → Existing Item**). Create `memorymigration/memory_test/snapshot_test.cpp` and add it to `memory_tests`. Start each test file with `#include "pch.h"`.

```c file:memorymigration/memory/layout_snapshot.h
#ifndef LAYOUT_SNAPSHOT_H
#define LAYOUT_SNAPSHOT_H

/* error.h's SET_ERROR calls snprintf but doesn't include stdio.h itself. */
#include <stdio.h>
#include "engine_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Declarations go here, one step at a time. */

#ifdef __cplusplus
}
#endif

#endif
```

```c file:memorymigration/memory/layout_snapshot.c
#include "layout_snapshot.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* C99 has no _Alignof: a type's alignment is the offset where it lands after one char. */
typedef struct { char c; RegionLayout row; } RegionAlignProbe;
typedef struct { char c; FieldLayout row; } FieldAlignProbe;
#define REGION_ALIGN offsetof(RegionAlignProbe, row)
#define FIELD_ALIGN offsetof(FieldAlignProbe, row)

bool layout_error(Error *err, const char *message)
{
    SET_ERROR(err, "%s", message);
    return false;
}
```

Declare `bool layout_error(Error *err, const char *message);` in the header; it's the one-line helper every failure path uses. The `memory` project doesn't set a C standard, so MSVC compiles it as its default C, which has no `_Alignof`. The probe structs give the same answer in plain C99. (The generated tables use `_Alignof` because Step 05 builds them with `/std:c11`.)

Put the fixtures every snapshot test shares at the top of `snapshot_test.cpp`: one region `Player` with one field `hp`, the same V1 shape Step 05 generates. `InArena` is how the tests check **ownership**: a pointer the host can keep must land inside the arena's used bytes.

```c file:memorymigration/memory_test/snapshot_test.cpp
#include "pch.h"
#include "layout_snapshot.h"
#include <stdint.h>
#include <stdlib.h>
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

### 3.1 `snapshot_name`: copy one string

```c file:memorymigration/memory/layout_snapshot.h
/* Copies name and its terminator into the arena. A measuring arena only counts the bytes. */
bool snapshot_name(Arena *arena, const char *name, const char **copy);
```

Stub: return `false`.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (fixtures and InArena)

TEST(SnapshotName, ReturnsTheSameSpelling)
{
    alignas(8) unsigned char bytes[16];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const char *copy = NULL;
    ASSERT_TRUE(snapshot_name(&arena, "hp", &copy));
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

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotName tests)

TEST(SnapshotName, OnlyCountsWhenMeasuring)
{
    Arena counter;
    arena_init(&counter, NULL, SIZE_MAX);
    const char *copy = "untouched";
    ASSERT_TRUE(snapshot_name(&counter, "hp", &copy));
    /* Two letters plus the terminator. */
    EXPECT_EQ(3u, counter.used);
    EXPECT_STREQ("untouched", copy);
}
```

> [!failure] Red
> `used` stays `0`, and `copy` was overwritten even though there's nowhere to copy to.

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

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotName tests)

TEST(SnapshotName, CopiesTheBytesIntoTheArena)
{
    unsigned char bytes[16];
    /* '#' everywhere, so a missing terminator would show up as extra characters. */
    memset(bytes, '#', sizeof(bytes));
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const char *copy = NULL;
    ASSERT_TRUE(snapshot_name(&arena, "hp", &copy));
    EXPECT_EQ((const char *)bytes, copy);
    EXPECT_STREQ("hp", copy);
}
```

> [!failure] Red
> `copy` still points at the string literal, not at `bytes`.

> [!success] Green
> Replace `*copy = name;` with a real copy. `memcpy` returns its destination, so one line copies and records where.

```c file:memorymigration/memory/layout_snapshot.c
        *copy = memcpy(arena->base + offset, name, bytes);
```

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotName tests)

TEST(SnapshotName, RefusesANameThatDoesNotFit)
{
    unsigned char bytes[2];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const char *copy = NULL;
    EXPECT_FALSE(snapshot_name(&arena, "hp", &copy));
    EXPECT_EQ(0u, arena.used);
}
```

It passes immediately: `arena_push` already refuses three bytes in a two-byte arena and leaves `used` alone. This is the payoff of §2: every fit check lives in one tested function, and everything built on it inherits the checks.

### 3.2 `pack_layout`: copy rows and names

![The V1 snapshot: a 48-byte RegionLayout row at 0x00, a 40-byte FieldLayout row at 0x30, then "Player" and a terminator at 0x58 and "hp" and a terminator at 0x5F, ending at 0x62 (98 bytes). region.fields points to 0x30, region.name to 0x58, fields[0].name to 0x5F.](diagrams/snapshot-pack.svg)

**Predict:** the order is region rows, then each region's field rows, then its names. Why do the rows come before the names? (Rows need 8-byte alignment and names need none. Putting the aligned things first means no padding for a single region; the diagram's last line shows where padding appears with two.)

```c file:memorymigration/memory/layout_snapshot.h
/* Copies count region rows, their field rows, and every name into the arena.
   Sets *rows to the copy (NULL when measuring). On failure the arena's cursor is partly advanced. */
bool pack_layout(const RegionLayout *source, uint32_t count, Arena *arena,
                 const RegionLayout **rows);
```

Stub: return `false`.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotName tests)

TEST(PackLayout, CopiesTheRegionValues)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &arena, &rows));
    EXPECT_EQ(1u, rows[0].field_count);
    EXPECT_EQ(4u, rows[0].size);
    EXPECT_STREQ("Player", rows[0].name);
}
```

> [!failure] Red
> `pack_layout` returns `false`, and the test stops at the `ASSERT_TRUE`.

> [!success] Green
> Fake it: `*rows = source; return true;` (cast `count` and `arena` to `void`). Borrowed again: the values are right, the ownership is wrong.

Before fixing ownership, make sure measuring and filling can never disagree. This test runs both and compares:

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing PackLayout tests)

TEST(PackLayout, MeasuresWhatItFills)
{
    Arena counter;
    arena_init(&counter, NULL, SIZE_MAX);
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &counter, &rows));
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &arena, &rows));
    EXPECT_GE(counter.used, sizeof(RegionLayout));
    EXPECT_EQ(counter.used, arena.used);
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

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing PackLayout tests)

TEST(PackLayout, OwnsTheRegionRows)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &arena, &rows));
    EXPECT_TRUE(InArena(&arena, rows, sizeof(RegionLayout)));
}
```

It passes. Mutation check: change `*rows = regions;` to `*rows = source;` and watch it fail. Restore it.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing PackLayout tests)

TEST(PackLayout, OwnsTheRegionName)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &arena, &rows));
    EXPECT_TRUE(InArena(&arena, rows[0].name, sizeof("Player")));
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
        // ... (keep storing the row)
```

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing PackLayout tests)

TEST(PackLayout, OwnsTheFieldRows)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &arena, &rows));
    ASSERT_TRUE(InArena(&arena, rows[0].fields, sizeof(FieldLayout)));
    EXPECT_EQ((uint32_t)STORAGE_I32, rows[0].fields[0].kind);
    EXPECT_STREQ("hp", rows[0].fields[0].name);
}
```

> [!failure] Red
> `rows[0].fields` still points at the fixture's `kPlayerFields`.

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
        // ... (keep storing the row)
```

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing PackLayout tests)

TEST(PackLayout, OwnsTheFieldNames)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &arena, &rows));
    EXPECT_TRUE(InArena(&arena, rows[0].fields[0].name, sizeof("hp")));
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

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing PackLayout tests)

TEST(PackLayout, AcceptsARegionWithoutFields)
{
    static const RegionLayout empty[] = {
        { .name = "Empty", .field_count = 0, .offset = 0, .size = 0, .alignment = 1,
          .fields = NULL },
    };
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(empty, 1, &arena, &rows));
    EXPECT_EQ(nullptr, rows[0].fields);
}
```

> [!failure] Red
> `pack_layout` returns `false`: reserving `0 * sizeof(FieldLayout)` bytes is an empty slice, which `arena_push` refuses (§2.7).

> [!success] Green
> Only reserve field rows when there are fields; otherwise leave `fields` as `NULL`. Wrap the `arena_push` call and the pointer assignment in `if (region->field_count != 0) { … }`. Rerun `PackLayout.*` and `SnapshotName.*`.

Two pins finish the function. Both pass because `arena_push` already does the work:

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing PackLayout tests)

TEST(PackLayout, PadsFieldRowsThatFollowNames)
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
    alignas(8) unsigned char bytes[512];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(two, 2, &arena, &rows));
    /* Enemy's field rows come right after the names "Player" and "hp". */
    EXPECT_EQ(0u, (uintptr_t)rows[1].fields % alignof(FieldLayout));
    EXPECT_STREQ("armor", rows[1].fields[0].name);
}

TEST(PackLayout, FailsWhenTheArenaIsTooSmall)
{
    Arena counter;
    arena_init(&counter, NULL, SIZE_MAX);
    const RegionLayout *rows = NULL;
    ASSERT_TRUE(pack_layout(kPlayerRegions, 1, &counter, &rows));
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, counter.used - 1);
    EXPECT_FALSE(pack_layout(kPlayerRegions, 1, &arena, &rows));
}
```

Mutation check for the first one: pass `1` instead of `FIELD_ALIGN` when reserving field rows. `Enemy`'s rows land at an odd address right after `"hp\0"` and the test fails. Restore it.

**Why this works.** Every pointer the host will follow (`regions`, each `name`, each `fields`) is rewritten to an address `arena_push` handed out, so all of them land inside the arena. Every byte is reserved through `arena_push`, so a measuring run counts exactly the bytes a filling run copies. Building each row on the stack (`copy`, `field`) and storing it only when there's memory lets one body of code serve both modes.

### 3.3 `snapshot_size`: the answer to "how many bytes?"

```c file:memorymigration/memory/layout_snapshot.h
/* Bytes snapshot_layout needs for this layout in a fresh, aligned arena; 0 if it can't be packed. */
size_t snapshot_size(const EngineLayout *layout);
```

Stub: return `0`.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing PackLayout tests)

TEST(SnapshotSize, CountsRowsNamesAndTerminators)
{
    EXPECT_EQ(sizeof(RegionLayout) + sizeof(FieldLayout) + sizeof("Player") + sizeof("hp"),
              snapshot_size(&kPlayerLayout));
}
```

> [!failure] Red
> `0` instead of `98` on x64 (48 + 40 + 7 + 3).

> [!success] Green
> Fake it: return that exact expression.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotSize tests)

TEST(SnapshotSize, MeasuresTheLayoutItIsGiven)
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
> The fake still answers 98.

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

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotSize tests)

TEST(SnapshotSize, ReturnsZeroForALayoutWithoutRegions)
{
    const EngineLayout layout = {
        .block_size = 0, .block_alignment = 1, .region_count = 0, .regions = NULL,
    };
    EXPECT_EQ(0u, snapshot_size(&layout));
}
```

It passes: zero region rows is an empty slice, so packing fails and the size is `0`. That's the ABI's "no valid size" answer, and `capture_layout` (§3.5) refuses it.

### 3.4 `snapshot_layout`: publish an owned copy

```c file:memorymigration/memory/layout_snapshot.h
/* Packs layout into a fresh, aligned arena and publishes the copy in *out.
   On failure: returns false, writes err, and leaves *arena and *out unchanged. */
bool snapshot_layout(const EngineLayout *layout, Arena *arena, EngineLayout *out, Error *err);
```

Stub: return `false`.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotSize tests)

TEST(SnapshotLayout, PublishesTheLayoutValues)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    EngineLayout out = {};
    Error err = {};
    ASSERT_TRUE(snapshot_layout(&kPlayerLayout, &arena, &out, &err)) << err.message;
    EXPECT_EQ(4u, out.block_size);
    ASSERT_EQ(1u, out.region_count);
    EXPECT_STREQ("hp", out.regions[0].fields[0].name);
}
```

> [!failure] Red
> `snapshot_layout` returns `false`.

> [!success] Green
> Fake it with the shallow copy from §1's diagram: `*out = *layout; return true;`.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotLayout tests)

TEST(SnapshotLayout, OwnsEveryRowAndName)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    EngineLayout out = {};
    Error err = {};
    ASSERT_TRUE(snapshot_layout(&kPlayerLayout, &arena, &out, &err)) << err.message;
    const RegionLayout *region = out.regions;
    EXPECT_TRUE(InArena(&arena, region, sizeof(RegionLayout)));
    EXPECT_TRUE(InArena(&arena, region->name, sizeof("Player")));
    EXPECT_TRUE(InArena(&arena, region->fields, sizeof(FieldLayout)));
    EXPECT_TRUE(InArena(&arena, region->fields[0].name, sizeof("hp")));
    EXPECT_EQ(snapshot_size(&kPlayerLayout), arena.used);
}
```

> [!failure] Red
> All four `InArena` checks fail and `arena.used` is `0`. This is the test that catches a shallow copy **before** any DLL unloads. Reading those pointers after an unload would crash or read garbage; this check fails cleanly.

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

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotLayout tests)

TEST(SnapshotLayout, RejectsAnArenaThatIsNotFresh)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    arena.used = 8;
    EngineLayout out = {};
    Error err = {};
    EXPECT_FALSE(snapshot_layout(&kPlayerLayout, &arena, &out, &err));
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

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotLayout tests)

TEST(SnapshotLayout, RejectsAMissingArena)
{
    EngineLayout out = {};
    Error err = {};
    EXPECT_FALSE(snapshot_layout(&kPlayerLayout, NULL, &out, &err));
    EXPECT_STREQ("expected a fresh layout arena and output", err.message);
}

TEST(SnapshotLayout, RejectsAMisalignedBase)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes + 1, sizeof(bytes) - 1);
    EngineLayout out = {};
    Error err = {};
    EXPECT_FALSE(snapshot_layout(&kPlayerLayout, &arena, &out, &err));
    EXPECT_STREQ("misaligned layout arena base", err.message);
}
```

> [!failure] Red
> `RejectsAMissingArena` passes. `RejectsAMisalignedBase` fails: `arena_push` quietly pads the first row by 7 bytes, so the copy succeeds.

> [!success] Green
> Check the base's alignment right after the fresh-arena check.

```c file:memorymigration/memory/layout_snapshot.c
    /* snapshot_size measured from address 0; only an aligned base pads the same way. */
    const uintptr_t base = (uintptr_t)arena->base;
    if (base % REGION_ALIGN != 0 || base % FIELD_ALIGN != 0) {
        return layout_error(err, "misaligned layout arena base");
    }
```

**Why refuse instead of padding?** The host allocated exactly `snapshot_size()` bytes. At a misaligned base the first row needs up to 7 bytes of padding that nobody paid for, so the copy could run out of room near the end. An explicit, early error beats a confusing "too small" later.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotLayout tests)

TEST(SnapshotLayout, ChangesNothingWhenTheArenaIsTooSmall)
{
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, snapshot_size(&kPlayerLayout) - 1);
    EngineLayout out = {};
    /* Sentinel: a failed call must not publish anything. */
    out.block_size = 123;
    Error err = {};
    EXPECT_FALSE(snapshot_layout(&kPlayerLayout, &arena, &out, &err));
    EXPECT_STREQ("layout arena too small", err.message);
    EXPECT_EQ(0u, arena.used);
    EXPECT_EQ(123u, out.block_size);
}
```

> [!failure] Red
> The message is empty and `arena.used` is no longer `0`: `pack_layout` advanced the caller's cursor before it ran out of room.

> [!success] Green
> Pack into a **copy** of the arena. Only a complete pack is published. Rerun `SnapshotLayout.*`.

```c file:memorymigration/memory/layout_snapshot.c
    // ... (keep both checks)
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

`Arena scratch = *arena;` copies three numbers, not the buffer. Both cursors point at the same memory, so the rows are written where they belong, but only the caller's `used` decides whether they count. A failed pack may leave stray bytes past `used`; nothing reads them.

### 3.5 `capture_layout`: the host side of the protocol

![capture_layout: measure gives a byte count (zero is an error, nothing allocated); malloc a scratch arena and call fill; on success the scratch arena becomes the caller's, on failure it is freed and the caller's arena stays untouched.](diagrams/capture-layout.svg)

This one belongs to the host. It takes the DLL's two exports as function pointers, which makes it testable with fake producers: no DLL needed.

```c file:memorymigration/memory/layout_snapshot.h
/* Asks measure for a size, allocates it, and lets fill copy a layout into it.
   On success the caller owns arena->base and must free() it. On failure *arena is unchanged. */
bool capture_layout(LayoutSizeFn measure, LayoutFn fill, const void *block, uint64_t block_size,
                    Arena *arena, EngineLayout *out, Error *err);
```

Stub: return `false`. Add the fake producers to `snapshot_test.cpp`. Unnamed parameters are how C++ says "deliberately unused".

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing SnapshotLayout tests)

static size_t ENGINE_CALL MeasureSixteen(void)
{
    return 16;
}

static size_t ENGINE_CALL MeasureZero(void)
{
    return 0;
}

static bool ENGINE_CALL FillOneByte(const void *, uint64_t, Arena *arena, EngineLayout *out, Error *)
{
    arena->base[0] = 7;
    arena->used = 1;
    out->region_count = 1;
    return true;
}

static bool ENGINE_CALL FillNothing(const void *, uint64_t, Arena *, EngineLayout *, Error *)
{
    return true;
}

static bool ENGINE_CALL FillFails(const void *, uint64_t, Arena *, EngineLayout *, Error *err)
{
    return layout_error(err, "fill failed");
}

TEST(CaptureLayout, HandsTheFilledArenaToTheCaller)
{
    Arena arena = {};
    EngineLayout out = {};
    Error err = {};
    ASSERT_TRUE(capture_layout(MeasureSixteen, FillOneByte, NULL, 0, &arena, &out, &err))
        << err.message;
    ASSERT_NE(nullptr, arena.base);
    EXPECT_EQ(16u, arena.capacity);
    EXPECT_EQ(1u, arena.used);
    EXPECT_EQ(7, arena.base[0]);
    EXPECT_EQ(1u, out.region_count);
    free(arena.base);
}
```

> [!failure] Red
> `capture_layout` returns `false`.

> [!success] Green
> Allocate what `measure` asks for and let `fill` write into the caller's arena directly. (The fill-failure test below shows why that's not good enough.)

```c file:memorymigration/memory/layout_snapshot.c
bool capture_layout(LayoutSizeFn measure, LayoutFn fill, const void *block, uint64_t block_size,
                    Arena *arena, EngineLayout *out, Error *err)
{
    const size_t bytes = measure();
    arena_init(arena, malloc(bytes), bytes);
    /* Not test-driven: malloc can't be made to fail on demand. */
    if (arena->base == NULL) {
        return layout_error(err, "could not allocate layout arena");
    }
    return fill(block, block_size, arena, out, err);
}
```

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing CaptureLayout tests)

TEST(CaptureLayout, RejectsAZeroSize)
{
    Arena arena = {};
    EngineLayout out = {};
    Error err = {};
    EXPECT_FALSE(capture_layout(MeasureZero, FillNothing, NULL, 0, &arena, &out, &err));
    EXPECT_STREQ("invalid layout arena size", err.message);
    EXPECT_EQ(nullptr, arena.base);
}
```

> [!failure] Red
> `malloc(0)` returned a non-null pointer on MSVC, the empty fill succeeded, and the capture "worked".

> [!success] Green
> Refuse `bytes == 0` right after `measure()`, with the message `"invalid layout arena size"`.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing CaptureLayout tests)

TEST(CaptureLayout, LeavesTheCallerArenaEmptyWhenFillFails)
{
    Arena arena = {};
    EngineLayout out = {};
    Error err = {};
    EXPECT_FALSE(capture_layout(MeasureSixteen, FillFails, NULL, 0, &arena, &out, &err));
    EXPECT_STREQ("fill failed", err.message);
    EXPECT_EQ(nullptr, arena.base);
}
```

> [!failure] Red
> The error is right, but `arena.base` now holds a buffer the caller never asked to own.

> [!success] Green
> Fill a scratch arena. Hand it over on success; free it on failure. Rerun `CaptureLayout.*`.

```c file:memorymigration/memory/layout_snapshot.c
    // ... (keep measure() and the zero check)
    Arena scratch;
    /* malloc returns memory aligned for any ordinary C type, so rows can start at base. */
    arena_init(&scratch, malloc(bytes), bytes);
    if (scratch.base == NULL) {
        return layout_error(err, "could not allocate layout arena");
    }
    if (!fill(block, block_size, &scratch, out, err)) {
        free(scratch.base);
        return false;
    }
    /* Hand the buffer to the caller only after fill succeeded. */
    *arena = scratch;
    return true;
}
```

The "aligned for any ordinary C type" guarantee is [C99 §7.20.3](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf); it's why `snapshot_layout`'s alignment check passes on a `malloc`'d arena.

### 3.6 Compile the generated tables and capture them

Compile the generator output now that `layout_snapshot.c` and `arena_push` exist. This is the first checkpoint that checks the generated text as C and uses the measured field offsets to copy state.

Regenerate both fixtures with the Step 05 commands so `build\v1` and `build\v2` are current. Create `memorymigration/memory_test/generated_v1.c` and `generated_v2.c` beside `test.cpp`. Use the snippet below for V1; for V2, change the three `_v1` aliases to `_v2` and include `build/v2/memory_layout.inc`. Add both to `memory_tests` as **Existing Items**, and set each file's properties to compile as C (`/TC`, C Language Standard **ISO C11**) with **Precompiled Header: Not Using**. Two translation units keep the incompatible `Player` definitions apart.

```c file:memorymigration/memory_test/generated_v1.c
/* Link these as ordinary test functions, not DLL exports. */
#define ENGINE_LAYOUT_EXPORT
#define engine_api_version generated_version_v1
#define engine_get_layout_size generated_layout_size_v1
#define engine_get_layout generated_layout_v1
#include "build/v1/memory_layout.inc"
```

The `#define`s rename the three exported functions before the include, so V1's and V2's copies can link into one executable. The test project's include path, `$(ProjectDir)..\memory`, finds `layout_snapshot.h`; the generated file finds its own `memory.h` and `engine_api.h` next to itself.

Append the test to `snapshot_test.cpp`. The helper can stop at a fatal assertion; the test still frees both buffers. It plans and copies with the Step 01a functions, so add `#include "memory.h"` at the top.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing CaptureLayout tests)

extern "C" size_t ENGINE_CALL generated_layout_size_v1(void);
extern "C" size_t ENGINE_CALL generated_layout_size_v2(void);
extern "C" bool ENGINE_CALL generated_layout_v1(const void *, uint64_t,
                                                Arena *, EngineLayout *, Error *);
extern "C" bool ENGINE_CALL generated_layout_v2(const void *, uint64_t,
                                                Arena *, EngineLayout *, Error *);

static void CheckGeneratedLayouts(Arena *source_arena, Arena *destination_arena)
{
    EngineLayout source_layout = {}, destination_layout = {};
    Error err = {};
    ASSERT_TRUE(capture_layout(generated_layout_size_v1, generated_layout_v1, NULL, 0,
                               source_arena, &source_layout, &err)) << err.message;
    ASSERT_TRUE(capture_layout(generated_layout_size_v2, generated_layout_v2, NULL, 0,
                               destination_arena, &destination_layout, &err)) << err.message;
    ASSERT_EQ(1u, source_layout.regions[0].field_count);
    ASSERT_EQ(2u, destination_layout.regions[0].field_count);
    EXPECT_STREQ("hp", source_layout.regions[0].fields[0].name);
    EXPECT_STREQ("hp", destination_layout.regions[0].fields[1].name);
    /* The compiler measured these from the generated offsetof expressions. */
    EXPECT_EQ(0u, source_layout.regions[0].fields[0].offset);
    EXPECT_EQ(sizeof(int32_t), destination_layout.regions[0].fields[1].offset);

    int32_t source_values[] = {37};
    int32_t destination_values[] = {12, 0};
    const MemoryBlock source = {
        .base = (unsigned char *)source_values, .capacity = sizeof(source_values),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)destination_values, .capacity = sizeof(destination_values),
    };
    CopyOp op = {};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source_layout, &destination_layout, &op, 1, &count));
    ASSERT_EQ(1u, count);
    ASSERT_TRUE(copy_field(&source, &destination, op));
    EXPECT_EQ(37, destination_values[1]);
    EXPECT_EQ(12, destination_values[0]);
}

TEST(GeneratedLayout, FileFixturesDriveTheSamePlanner)
{
    Arena source_arena = {}, destination_arena = {};
    CheckGeneratedLayouts(&source_arena, &destination_arena);
    free(destination_arena.base);
    free(source_arena.base);
}
```

Build and run `GeneratedLayout.*`. This is an **integration check** over code you already test-drove, so it should pass on the first run. If the link fails with an unresolved `snapshot_layout` or `arena_push`, `layout_snapshot.c` or the new `arena.c` isn't in the `memory` project yet.

**Mutation check.** Swap the two field lines in `schemas\player-v2.mem` so `hp` comes first, regenerate V2, rebuild, and predict which assertions fail before you run.

> [!question]- Answer
> `fields[1].name` is now `"ammo"`, and `hp`'s offset is `0`. The plan copies `37` to offset `0`, so `destination_values[1]` stays `0` and `destination_values[0]` becomes `37`. Restore V2's order and regenerate.

### 3.7 Refuse a live block the build can't describe

Step 05's template accepts `block` and `block_size` and ignores them. A host that passes a live block expects live offsets, and silently getting the aggregate's offsets back would migrate to the wrong bytes.

```c file:memorymigration/memory_test/snapshot_test.cpp
// ... (your existing GeneratedLayout test)

TEST(GeneratedLayout, RejectsALiveBlockWithoutAHook)
{
    int32_t block[1] = {0};
    alignas(8) unsigned char bytes[256];
    Arena arena;
    arena_init(&arena, bytes, sizeof(bytes));
    EngineLayout out = {};
    Error err = {};
    EXPECT_FALSE(generated_layout_v1(block, sizeof(block), &arena, &out, &err));
    EXPECT_STREQ("this fixture only describes a fixed layout", err.message);
}
```

> [!failure] Red
> `generated_layout_v1` returns `true`.

> [!success] Green
> In `memorymigration/memory/templates/memory_layout_suffix.inc`, replace the two `(void)` lines in `engine_get_layout` with a refusal, after the `err == NULL` check. Regenerate V1 and V2, rebuild, and rerun `GeneratedLayout.*`.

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

Three small DLLs drive this section. Each is a source file in `memorymigration/memory_test/` that you build with `cl /LD`; none of them is added to a Visual Studio project.

```c file:memorymigration/memory_test/snapshot_fixture.c
#include "memory_layout.inc"
```

```c file:memorymigration/memory_test/abi_fixture.c
#include <stdint.h>

#ifndef FIXTURE_VERSION
#error Build with /DFIXTURE_VERSION=<n>u
#endif

/* Exports only the version, so a host check that trusts it would find no layout exports. */
__declspec(dllexport) uint32_t __cdecl engine_api_version(void)
{
    return FIXTURE_VERSION;
}
```

`snapshot_fixture.c` is the whole engine for now: the generated tables plus the template's three exports. `abi_fixture.c` builds two broken modules from one file: version `1` (wrong ABI) and version `2` with no layout exports. Build all three from `memorymigration\memory_test` in the x64 Native Tools Command Prompt, after regenerating `build\v1`:

```cmd
cl /nologo /W4 /TC /std:c11 /LD /I..\memory /Ibuild\v1 snapshot_fixture.c ..\memory\layout_snapshot.c ..\memory\arena.c /Fobuild\v1\ /Febuild\v1\snapshot_fixture.dll
cl /nologo /W4 /TC /LD /DFIXTURE_VERSION=1u abi_fixture.c /Fobuild\wrong_abi.obj /Febuild\wrong_abi.dll
cl /nologo /W4 /TC /LD /DFIXTURE_VERSION=2u abi_fixture.c /Fobuild\no_layout.obj /Febuild\no_layout.dll
```

`/Ibuild\v1` makes `#include "memory_layout.inc"` find V1's generated file; `/I..\memory` finds `layout_snapshot.h` and `arena.h`. `layout_snapshot.c` and `arena.c` are compiled into the DLL because the template's exports call them. `/Fobuild\v1\` (with the trailing backslash) puts all three object files there. **Rebuild after every regeneration**: a stale DLL tests last time's tables.

The tests need to find these files from wherever Test Explorer runs them. Set `ENGINE_TEST_DIR` to the absolute `memory_test` path. In the developer prompt, stay in `memorymigration\memory_test` and run `set "ENGINE_TEST_DIR=%CD%"`. After adding the `Platform` tests in §4.3, build **Debug | x64** and run:

```cmd
..\x64\Debug\memory_test.exe --gtest_filter=Platform.*
```

If your solution uses a different executable name or output directory, use the path reported by the build. A run that says `Running 0 tests` isn't a pass: check that `dll_test.cpp` is in the project and that you rebuilt the executable.

For Test Explorer, create this `.runsettings` file, replace the path, and select it under **Test → Configure Run Settings** ([Microsoft run settings](https://learn.microsoft.com/en-us/visualstudio/test/configure-unit-tests-by-using-a-dot-runsettings-file)):

```xml file:memorymigration/memory_test/engine-fixtures.runsettings
<RunSettings>
  <RunConfiguration>
    <EnvironmentVariables>
      <ENGINE_TEST_DIR>C:\path\to\engine\memorymigration\memory_test</ENGINE_TEST_DIR>
    </EnvironmentVariables>
  </RunConfiguration>
</RunSettings>
```

### 4.2 Let the tests use the platform layer

DLL loading is platform code, and the repository already has a boundary for it: [`platform.h`](../platform.h) declares `load_library`, and [`msvc.c`](../msvc.c) implements it with `LoadLibraryA`. It's missing two things the host needs: finding an export and unloading.

First make `platform.h` usable from C++, the same way you guarded `lexer.h` in Step 05: add the `#ifdef __cplusplus extern "C" {` block after its includes and close it before `#endif`. Then declare the two functions next to `load_library`:

```c file:platform.h
bool load_library(const char* name, PlatformLibrary* out, Error* err);
/* NULL if the library doesn't export name. */
void* library_symbol(PlatformLibrary* library, const char* name);
bool unload_library(PlatformLibrary* library, Error* err);
```

Add stubs at the end of `msvc.c`: `library_symbol` returns `NULL`; `unload_library` returns `true` and does nothing.

The test executable needs `msvc.c` compiled in. Create `memorymigration/memory_test/platform_msvc.c`, add it to `memory_tests`, and set it to compile as C with no precompiled header, like the generated files:

```c file:memorymigration/memory_test/platform_msvc.c
/* Compiles the root platform layer into the test executable; devenv includes it the same way. */
#include "../../msvc.c"
```

Don't add the repository root to the include path: the root has its own `string.h`, which would hide the standard one (Step 05 §5 hit the same trap). Relative includes reach it safely.

Create `memorymigration/memory_test/dll_test.cpp` and add it to `memory_tests`. The two helpers are the only Windows-specific test code. [`GetModuleHandleA`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getmodulehandlea) returns `NULL` once a module is no longer mapped, which lets a test observe an unload. §4.4 replaces the `platform.h` include with `engine_host.h`, which includes it.

```c file:memorymigration/memory_test/dll_test.cpp
#include "pch.h"
#include "../../platform.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* Builds the absolute path of a file under memory_test\build. */
static bool FixturePath(const char *relative, char *path, size_t capacity)
{
    /* Test Explorer runs from the executable's folder, so find fixtures from an absolute root. */
    char dir[MAX_PATH];
    const DWORD length = GetEnvironmentVariableA("ENGINE_TEST_DIR", dir, sizeof(dir));
    if (length == 0 || length >= sizeof(dir)) {
        return false;
    }
    const int written = snprintf(path, capacity, "%s\\build\\%s", dir, relative);
    return written > 0 && (size_t)written < capacity;
}

/* True while the DLL at path is mapped into this process. */
static bool IsLoaded(const char *path)
{
    return GetModuleHandleA(path) != NULL;
}
```

### 4.3 `library_symbol` and `unload_library`

```c file:memorymigration/memory_test/dll_test.cpp
// ... (FixturePath and IsLoaded)

TEST(Platform, FindsAnExport)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\snapshot_fixture.dll", path, sizeof(path)));
    PlatformLibrary library = {};
    Error err = {};
    ASSERT_TRUE(load_library(path, &library, &err)) << err.message;
    EXPECT_NE(nullptr, library_symbol(&library, "engine_api_version"));
    EXPECT_TRUE(unload_library(&library, &err)) << err.message;
}
```

> [!failure] Red
> `library_symbol` returns `NULL`. (If `load_library` fails instead, check `ENGINE_TEST_DIR` and that `snapshot_fixture.dll` exists.)

> [!success] Green
> Ask Windows for the export ([`GetProcAddress`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getprocaddress)).

```c file:msvc.c
void* library_symbol(PlatformLibrary* library, const char* name) {
    /* FARPROC to void*: not ISO C, but Windows and POSIX both guarantee code and data pointers match. */
    return (void*)GetProcAddress((HMODULE)library->native.win_module, name);
}
```

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing Platform tests)

TEST(Platform, ReturnsNullForAMissingExport)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\snapshot_fixture.dll", path, sizeof(path)));
    PlatformLibrary library = {};
    Error err = {};
    ASSERT_TRUE(load_library(path, &library, &err)) << err.message;
    EXPECT_EQ(nullptr, library_symbol(&library, "no_such_export"));
    EXPECT_TRUE(unload_library(&library, &err)) << err.message;
}

TEST(Platform, UnloadReleasesTheModule)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\snapshot_fixture.dll", path, sizeof(path)));
    PlatformLibrary library = {};
    Error err = {};
    ASSERT_TRUE(load_library(path, &library, &err)) << err.message;
    ASSERT_TRUE(IsLoaded(path));
    EXPECT_TRUE(unload_library(&library, &err)) << err.message;
    EXPECT_FALSE(IsLoaded(path));
}
```

> [!failure] Red
> `ReturnsNullForAMissingExport` passes. `UnloadReleasesTheModule` fails: the stub never unloads, so the DLL is still mapped.

> [!success] Green
> Call [`FreeLibrary`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-freelibrary), report a failure the same way `load_library` does, and forget the handle. Rerun `Platform.*`.

```c file:msvc.c
bool unload_library(PlatformLibrary* library, Error* err) {
    if (!FreeLibrary((HMODULE)library->native.win_module)) {
        SET_ERROR(err, "FreeLibrary(\"%s\") failed, err = %lu", library->name, GetLastError());
        return false;
    }
    /* The handle is dead now; clearing it turns a second unload into an obvious error. */
    library->native.win_module = NULL;
    return true;
}
```

A future POSIX `platform_posix.c` maps these to [`dlsym`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlsym.html) and [`dlclose`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlclose.html); nothing above the platform layer changes.

### 4.4 `engine_module_open`: trust exports only after checking them

![Opening a module: load the library, check engine_api_version equals 2, resolve both layout exports. For an instance, also resolve the state exports, allocate and initialize the block, and capture the live layout. Every failure unloads the module.](diagrams/engine-module.svg)

**Predict:** why check the version *before* resolving the layout exports, when both lookups are cheap? (A different version might export functions with the same names and different signatures. Calling one through the wrong function-pointer type is undefined behavior.)

Create `memorymigration/memory/engine_host.h` and `engine_host.c`, and add both to the `memory` project. In `dll_test.cpp`, replace `#include "../../platform.h"` with `#include "engine_host.h"`.

```c file:memorymigration/memory/engine_host.h
#ifndef ENGINE_HOST_H
#define ENGINE_HOST_H

#include "memory.h"
#include "layout_snapshot.h"
#include "../../platform.h"

#ifdef __cplusplus
extern "C" {
#endif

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
    MemoryBlock block;
    Arena layout_arena;
    EngineLayout layout;
} EngineInstance;

bool engine_module_open(const char *path, EngineModule *out, Error *err);
bool engine_module_close(EngineModule *module, Error *err);
bool engine_instance_open(const char *path, EngineInstance *out, Error *err);
bool engine_instance_close(EngineInstance *instance, Error *err);

#ifdef __cplusplus
}
#endif

#endif
```

`EngineInstance` and `engine_instance_*` are used in §5; declare them now so the header is written once. Start `engine_host.c` with stubs: `engine_module_open` returns `false`, `engine_module_close` returns `true`, `engine_instance_open` returns `false`, `engine_instance_close` returns `true`.

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing Platform tests)

TEST(EngineModule, OpensAFixture)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\snapshot_fixture.dll", path, sizeof(path)));
    EngineModule module = {};
    Error err = {};
    ASSERT_TRUE(engine_module_open(path, &module, &err)) << err.message;
    EXPECT_NE(nullptr, module.layout_size);
    EXPECT_NE(nullptr, module.layout);
    EXPECT_TRUE(engine_module_close(&module, &err)) << err.message;
}
```

> [!failure] Red
> `engine_module_open` returns `false`.

> [!success] Green
> Load the library and resolve the two layout exports. No checks yet.

```c file:memorymigration/memory/engine_host.c
#include "engine_host.h"
#include <stdint.h>
#include <stdlib.h>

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

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing EngineModule tests)

TEST(EngineModule, ReportsAMissingFile)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("no_such_module.dll", path, sizeof(path)));
    EngineModule module = {};
    Error err = {};
    EXPECT_FALSE(engine_module_open(path, &module, &err));
    EXPECT_NE(nullptr, strstr(err.message, "LoadLibraryA"));
}

TEST(EngineModule, RejectsAnIncompatibleAbi)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("wrong_abi.dll", path, sizeof(path)));
    EngineModule module = {};
    Error err = {};
    EXPECT_FALSE(engine_module_open(path, &module, &err));
    EXPECT_STREQ("missing or incompatible engine ABI", err.message);
    /* A rejected module must not stay mapped. */
    EXPECT_FALSE(IsLoaded(path));
}
```

> [!failure] Red
> `ReportsAMissingFile` passes: `load_library` already reports it. `RejectsAnIncompatibleAbi` fails three times: the open succeeds, there's no message, and the DLL stays mapped.

> [!success] Green
> Check the version right after loading. On failure, unload before returning.

```c file:memorymigration/memory/engine_host.c
/* Unloads after a failed check and reports the check, not the unload. */
static bool close_after_failure(EngineModule *module, Error *err, const char *message)
{
    Error unload_err;
    /* The first problem is the useful one; a second error here would only hide it. */
    unload_library(&module->library, &unload_err);
    module->is_open = false;
    return layout_error(err, message);
}

bool engine_module_open(const char *path, EngineModule *out, Error *err)
{
    // ... (keep load_library and is_open)
    /* Check the version before trusting any other export's signature. */
    VersionFn version = (VersionFn)library_symbol(&out->library, "engine_api_version");
    if (version == NULL || version() != ENGINE_API_VERSION) {
        return close_after_failure(out, err, "missing or incompatible engine ABI");
    }
    // ... (keep resolving the layout exports)
}
```

`close_after_failure` is `static`: it only sequences two tested calls, and every test in this group runs it.

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing EngineModule tests)

TEST(EngineModule, RejectsAModuleWithoutLayoutExports)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("no_layout.dll", path, sizeof(path)));
    EngineModule module = {};
    Error err = {};
    EXPECT_FALSE(engine_module_open(path, &module, &err));
    EXPECT_STREQ("missing layout export", err.message);
    EXPECT_FALSE(IsLoaded(path));
}
```

> [!failure] Red
> `no_layout.dll` passes the version check, and the open succeeds with two `NULL` function pointers.

> [!success] Green
> After resolving them, refuse a module missing either export:

```c file:memorymigration/memory/engine_host.c
    if (out->layout_size == NULL || out->layout == NULL) {
        return close_after_failure(out, err, "missing layout export");
    }
    return true;
```

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing EngineModule tests)

TEST(EngineModule, CloseUnloadsTheModule)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\snapshot_fixture.dll", path, sizeof(path)));
    EngineModule module = {};
    Error err = {};
    ASSERT_TRUE(engine_module_open(path, &module, &err)) << err.message;
    ASSERT_TRUE(engine_module_close(&module, &err)) << err.message;
    EXPECT_FALSE(IsLoaded(path));
    EXPECT_EQ(nullptr, module.layout);
}
```

> [!failure] Red
> The stub close does nothing: the DLL stays mapped and `layout` still points into it.

> [!success] Green
> Rerun `EngineModule.*` and `Platform.*`.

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

### 4.5 Prove a snapshot outlives its DLL

These two tests connect everything from §2–§4 across a real unload. They're integration checks over tested pieces, so expect them to pass on the first run.

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing EngineModule tests)

TEST(DllSnapshot, NamesSurviveTheUnload)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\snapshot_fixture.dll", path, sizeof(path)));
    EngineModule module = {};
    Arena arena = {};
    EngineLayout layout = {};
    Error err = {};
    ASSERT_TRUE(engine_module_open(path, &module, &err)) << err.message;
    const bool captured = capture_layout(module.layout_size, module.layout, NULL, 0,
                                         &arena, &layout, &err);
    ASSERT_TRUE(engine_module_close(&module, &err)) << err.message;
    /* Everything below reads host memory only: the DLL is gone. */
    ASSERT_TRUE(captured) << err.message;
    ASSERT_EQ(1u, layout.region_count);
    EXPECT_STREQ("Player", layout.regions[0].name);
    EXPECT_STREQ("hp", layout.regions[0].fields[0].name);
    free(arena.base);
}

TEST(DllSnapshot, ErrorSurvivesTheUnload)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\snapshot_fixture.dll", path, sizeof(path)));
    EngineModule module = {};
    Error err = {};
    ASSERT_TRUE(engine_module_open(path, &module, &err)) << err.message;
    const size_t bytes = module.layout_size();
    unsigned char *buffer = (unsigned char *)malloc(bytes);
    Arena arena;
    /* One byte short of what the DLL asked for. */
    arena_init(&arena, buffer, bytes - 1);
    EngineLayout layout = {.block_size = 123};
    const bool filled = module.layout(NULL, 0, &arena, &layout, &err);
    Error close_err = {};
    EXPECT_TRUE(engine_module_close(&module, &close_err)) << close_err.message;
    EXPECT_FALSE(filled);
    EXPECT_EQ(0u, arena.used);
    EXPECT_EQ(123u, layout.block_size);
    EXPECT_STREQ("layout arena too small", err.message);
    free(buffer);
}
```

Run `DllSnapshot.*` with the working DLL. Expect both cases to pass. `ErrorSurvivesTheUnload` checks that the one-byte-short fill published neither a cursor nor a layout. The error remains readable because `Error.message` is an array inside the host's struct, and a separate `close_err` keeps unload from overwriting it.

**Predict, then verify safely.** Temporarily make `snapshot_layout` shallow again (`*out = *layout; return true;` at the top). Rebuild the test executable and run **only** `SnapshotLayout.OwnsEveryRowAndName`. Its range checks should fail while the original tables are still alive. Do not run `DllSnapshot.*` against a shallow build: dereferencing its pointers after unload is undefined. Restore the deep copy, rebuild the test executable and `snapshot_fixture.dll`, and rerun `SnapshotLayout.*` and `DllSnapshot.*`.

## 5. Give each DLL its own live block

A real engine keeps an index at the start of its block (Step 02) that says where each region lives, and that placement can differ between builds. The generated tables only know offsets *within* `Player`. The live layout combines the two: the region offset from this instance's index, and the field offsets from the table.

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

__declspec(dllexport) uint64_t ENGINE_CALL engine_state_size(void)
{
    return sizeof(FixtureState);
}

__declspec(dllexport) bool ENGINE_CALL engine_init(void *block, uint64_t size, Error *err)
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
__declspec(dllexport) void ENGINE_CALL engine_read_values(const void *block,
                                                          int32_t *hp, int32_t *ammo)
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

`engine_read_values` is how the tests check results through the engine's normal access path: V2's code reading V2's struct. The host never casts the block to `FixtureState`.

Make the incompatible candidate: create `memorymigration/memory_test/schemas/player-bad.mem` by copying V2's schema and changing `i32 hp` to `u32 hp`. Generate it and build the three engine DLLs from `memorymigration\memory_test`. Stop at the first failure so you never test a stale module:

```cmd
mkdir build\bad
build\devenv.exe --generate schemas\player-bad.mem build\bad
cl /nologo /W4 /TC /std:c11 /LD /I..\memory /Ibuild\v1 engine_fixture.c ..\memory\layout_snapshot.c ..\memory\arena.c /Fobuild\v1\ /Febuild\v1\engine_v1.dll
cl /nologo /W4 /TC /std:c11 /LD /DPLAYER_HAS_AMMO /I..\memory /Ibuild\v2 engine_fixture.c ..\memory\layout_snapshot.c ..\memory\arena.c /Fobuild\v2\ /Febuild\v2\engine_v2.dll
cl /nologo /W4 /TC /std:c11 /LD /DPLAYER_HAS_AMMO /I..\memory /Ibuild\bad engine_fixture.c ..\memory\layout_snapshot.c ..\memory\arena.c /Fobuild\bad\ /Febuild\bad\engine_bad.dll
```

Add the read helper to `dll_test.cpp`, after `IsLoaded`:

```c file:memorymigration/memory_test/dll_test.cpp
// ... (FixturePath and IsLoaded)

typedef void (ENGINE_CALL *ReadFn)(const void *block, int32_t *hp, int32_t *ammo);

/* Calls the fixture's own read export: the engine's normal access path, not a host cast. */
static void ReadValues(EngineInstance *instance, int32_t *hp, int32_t *ammo)
{
    ReadFn read = (ReadFn)library_symbol(&instance->module.library, "engine_read_values");
    ASSERT_NE(nullptr, read);
    read(instance->block.base, hp, ammo);
}
```

### 5.2 `engine_instance_open`: the host owns the block, the engine fills it

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing DllSnapshot tests)

TEST(EngineInstance, InitializesTheBlock)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\engine_v1.dll", path, sizeof(path)));
    EngineInstance instance = {};
    Error err = {};
    ASSERT_TRUE(engine_instance_open(path, &instance, &err)) << err.message;
    int32_t hp = 0, ammo = 0;
    ReadValues(&instance, &hp, &ammo);
    EXPECT_EQ(37, hp);
    EXPECT_TRUE(engine_instance_close(&instance, &err)) << err.message;
}
```

> [!failure] Red
> The stub returns `false`.

> [!success] Green
> Open the module, resolve the state exports, allocate what the engine asks for, and let it initialize. No layout capture yet.

```c file:memorymigration/memory/engine_host.c
bool engine_instance_open(const char *path, EngineInstance *out, Error *err)
{
    *out = (EngineInstance){0};
    if (!engine_module_open(path, &out->module, err)) {
        return false;
    }
    StateSizeFn state_size = (StateSizeFn)library_symbol(&out->module.library, "engine_state_size");
    InitFn init = (InitFn)library_symbol(&out->module.library, "engine_init");
    if (state_size == NULL || init == NULL) {
        return close_after_failure(&out->module, err, "missing state export");
    }
    const uint64_t bytes = state_size();
    if (bytes == 0 || bytes > SIZE_MAX) {
        return close_after_failure(&out->module, err, "invalid state size");
    }
    /* shortcut: malloc stands in for host-owned pages; use the platform page allocator with the reload loop. */
    out->block.base = malloc((size_t)bytes);
    out->block.capacity = (size_t)bytes;
    Error close_err;
    if (out->block.base == NULL) {
        engine_instance_close(out, &close_err);
        return layout_error(err, "could not allocate state block");
    }
    /* init has already written err; close_err only keeps it from being overwritten. */
    if (!init(out->block.base, bytes, err)) {
        engine_instance_close(out, &close_err);
        return false;
    }
    return true;
}
```

`malloc` is aligned for any ordinary C type, which covers `FixtureState`. The real host will use page-granular memory from the platform layer (`VirtualAlloc` on Windows), so it can reserve address space for growth; that comes with the reload loop.

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing EngineInstance tests)

TEST(EngineInstance, CloseUnloadsAndReleasesTheBlock)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\engine_v1.dll", path, sizeof(path)));
    EngineInstance instance = {};
    Error err = {};
    ASSERT_TRUE(engine_instance_open(path, &instance, &err)) << err.message;
    EXPECT_TRUE(engine_instance_close(&instance, &err)) << err.message;
    EXPECT_FALSE(IsLoaded(path));
    EXPECT_EQ(nullptr, instance.block.base);
}
```

> [!failure] Red
> The stub close leaves the DLL mapped and the block allocated.

> [!success] Green
> Free host memory even if the unload fails: the host owns it either way.

```c file:memorymigration/memory/engine_host.c
bool engine_instance_close(EngineInstance *instance, Error *err)
{
    const bool unloaded = engine_module_close(&instance->module, err);
    free(instance->layout_arena.base);
    free(instance->block.base);
    instance->layout_arena = (Arena){0};
    instance->block = (MemoryBlock){0};
    return unloaded;
}
```

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing EngineInstance tests)

TEST(EngineInstance, RejectsAModuleWithoutState)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\snapshot_fixture.dll", path, sizeof(path)));
    EngineInstance instance = {};
    Error err = {};
    EXPECT_FALSE(engine_instance_open(path, &instance, &err));
    EXPECT_STREQ("missing state export", err.message);
    EXPECT_FALSE(IsLoaded(path));
}
```

It passes: `snapshot_fixture.dll` has the layout ABI but no state exports, and `close_after_failure` unloads it.

### 5.3 Capture the live layout

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing EngineInstance tests)

TEST(EngineInstance, CapturesTheLiveLayout)
{
    char path[1024];
    ASSERT_TRUE(FixturePath("v1\\engine_v1.dll", path, sizeof(path)));
    EngineInstance instance = {};
    Error err = {};
    ASSERT_TRUE(engine_instance_open(path, &instance, &err)) << err.message;
    ASSERT_EQ(1u, instance.layout.region_count);
    /* x64 V1: an 8-byte index, one 4-byte engine word, then Player. */
    EXPECT_EQ(12u, instance.layout.regions[0].offset);
    EXPECT_EQ(instance.block.capacity, instance.layout.block_size);
    EXPECT_TRUE(engine_instance_close(&instance, &err)) << err.message;
}
```

> [!failure] Red
> `region_count` is `0`: the instance never asked for a layout.

After `init` succeeds, ask the DLL to describe this live block and capture the result in the instance's arena. Replace the `init` check in `engine_instance_open`, rebuild, and rerun `EngineInstance.*`:

```c file:memorymigration/memory/engine_host.c
    /* Each failure below has already written err; close_err only keeps it from being overwritten. */
    if (!init(out->block.base, bytes, err) ||
        !capture_layout(out->module.layout_size, out->module.layout,
                        out->block.base, bytes, &out->layout_arena, &out->layout, err)) {
        engine_instance_close(out, &close_err);
        return false;
    }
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

// ... (keep fixed_layout, engine_api_version, engine_get_layout_size)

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

Then make `#define ENGINE_LIVE_LAYOUT` the first line of `engine_fixture.c` (before the include), and add `describe_live` after `engine_init`:

```c file:memorymigration/memory_test/engine_fixture.c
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
    layout->block_alignment = _Alignof(FixtureState);
    return true;
}
```

Regenerate V1, V2, and bad; rebuild the three engine DLLs and `snapshot_fixture.dll`; rerun `EngineInstance.*`, `GeneratedLayout.*`, and `DllSnapshot.*`. `CapturesTheLiveLayout` now reports offset `12`, and `RejectsALiveBlockWithoutAHook` still passes because `generated_v1.c` doesn't define `ENGINE_LIVE_LAYOUT`.

**Why this works.** `snapshot_layout` copies whatever rows `layout.regions` points at, so `describe_live` only has to swap in one row with a different `offset`. The field rows inside it still point at the generated `fields_Player`, and the packer copies those too. `live_region` is declared outside the `if` because the snapshot call reads it after the `if` ends. One `live_region` covers this one-region fixture; a multi-region engine would fill an array of them.

## 6. Diff the descriptions into a copy plan

### 6.1 `migrate_block`: plan, then copy everything or nothing

Step 01a's `build_copy_plan` and `copy_field` do the real work. `migrate_block` puts them together and checks what the planner can't know: the backing blocks must be at least as big as their layouts claim. For this exercise, pass valid layout and block descriptors, a live `Error` output, and distinct, non-overlapping backing ranges as in [Step 01](01-first-memory-migration-test.md). This is not an in-place migration API. Test it first with hand-written layouts and no DLLs.

Declare it in `memorymigration/memory/memory.h`, before `describe_game`, and add a stub to `memory.c` that returns `false`. Add `#include <stdio.h>` to `memory.c` for `SET_ERROR`'s `snprintf`. Create `memorymigration/memory_test/migrate_test.cpp` and add it to `memory_tests`:

```c file:memorymigration/memory/memory.h
/* Plans with build_copy_plan and copies every matching field, or copies nothing. */
bool migrate_block(const EngineLayout *source_layout, const MemoryBlock *source,
                   const EngineLayout *destination_layout, const MemoryBlock *destination,
                   Error *err);
```

```c file:memorymigration/memory_test/migrate_test.cpp
#include "pch.h"
#include "memory.h"
#include <stdint.h>

static const FieldLayout kV1Fields[] = {
    { .name = "hp", .kind = STORAGE_I32, .offset = 0, .size = 4, .alignment = 4 },
};
static const RegionLayout kV1Regions[] = {
    { .name = "Player", .field_count = 1, .offset = 0, .size = 4, .alignment = 4,
      .fields = kV1Fields },
};
static const EngineLayout kV1 = {
    .block_size = 4, .block_alignment = 4, .region_count = 1, .regions = kV1Regions,
};
static const FieldLayout kV2Fields[] = {
    { .name = "ammo", .kind = STORAGE_I32, .offset = 0, .size = 4, .alignment = 4 },
    { .name = "hp", .kind = STORAGE_I32, .offset = 4, .size = 4, .alignment = 4 },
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

TEST(MigrateBlock, CopiesAMatchingField)
{
    int32_t source_values[] = {37};
    int32_t destination_values[] = {12, 0};
    const MemoryBlock source = BlockOf(source_values, sizeof(source_values));
    const MemoryBlock destination = BlockOf(destination_values, sizeof(destination_values));
    Error err = {};
    ASSERT_TRUE(migrate_block(&kV1, &source, &kV2, &destination, &err)) << err.message;
    EXPECT_EQ(37, destination_values[1]);
    EXPECT_EQ(12, destination_values[0]);
}
```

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

```c file:memorymigration/memory_test/migrate_test.cpp
// ... (your existing MigrateBlock test)

TEST(MigrateBlock, AddsTheRegionOffset)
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
    Error err = {};
    ASSERT_TRUE(migrate_block(&kV1, &source, &moved, &destination, &err)) << err.message;
    EXPECT_EQ(37, destination_values[3]);
    EXPECT_EQ(12, destination_values[2]);
}
```

> [!failure] Red
> `37` lands at index 1, not index 3: the fake ignores where `Player` starts.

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

```c file:memorymigration/memory_test/migrate_test.cpp
// ... (your existing MigrateBlock tests)

TEST(MigrateBlock, RejectsAKindChange)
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
    Error err = {};
    EXPECT_FALSE(migrate_block(&kV1, &source, &bad, &destination, &err));
    EXPECT_STREQ("layouts are incompatible", err.message);
    EXPECT_EQ(0, destination_values[1]);
}
```

> [!failure] Red
> The planner refuses the `i32`-to-`u32` change, but `err.message` is empty.

> [!success] Green
> Remove `(void)err;` and report the refusal: `SET_ERROR(err, "%s", "layouts are incompatible");` before the first `return false;`.

```c file:memorymigration/memory_test/migrate_test.cpp
// ... (your existing MigrateBlock tests)

TEST(MigrateBlock, CopiesNothingIntoABlockSmallerThanItsLayout)
{
    /* V2 to V2 plans two copies. The destination's layout claims 8 bytes, but it has 4. */
    int32_t source_values[] = {99, 37};
    int32_t destination_values[] = {12};
    const MemoryBlock source = BlockOf(source_values, sizeof(source_values));
    const MemoryBlock destination = BlockOf(destination_values, sizeof(destination_values));
    Error err = {};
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
    // ... (keep the plan)
    for (size_t i = 0; i < count; ++i) {
        /* Unreachable after the check above; kept so a planner bug can't fail silently. */
        if (!copy_field(source, destination, ops[i])) {
            SET_ERROR(err, "%s", "copy out of bounds");
            return false;
        }
    }
    return true;
```

**Why this is all-or-nothing.** The planner already checks that every region fits inside its layout's `block_size` and every field inside its region. Once `block_size <= capacity` holds for both blocks, every planned copy is in bounds, so no copy can fail partway. That's what makes the up-front check enough.

### 6.2 Migrate between two live DLLs

Every piece is tested. These three integration tests prove they connect across real modules. Add the helpers and tests to `dll_test.cpp`:

```c file:memorymigration/memory_test/dll_test.cpp
// ... (your existing EngineInstance tests)

static bool OpenFixture(const char *relative, EngineInstance *instance, Error *err)
{
    char path[1024];
    if (!FixturePath(relative, path, sizeof(path))) {
        return layout_error(err, "set ENGINE_TEST_DIR to the absolute memory_test path");
    }
    return engine_instance_open(path, instance, err);
}

static void CheckMigratesHp(EngineInstance *v1, EngineInstance *v2, bool unload_source_first)
{
    Error err = {};
    if (unload_source_first) {
        ASSERT_TRUE(engine_module_close(&v1->module, &err)) << err.message;
    }
    ASSERT_TRUE(migrate_block(&v1->layout, &v1->block, &v2->layout, &v2->block, &err))
        << err.message;
    int32_t hp = 0, ammo = 0;
    ReadValues(v2, &hp, &ammo);
    EXPECT_EQ(37, hp);
    EXPECT_EQ(12, ammo);
}

TEST(DllMigration, MigratesHpIntoV2)
{
    EngineInstance v1 = {}, v2 = {};
    Error err = {};
    const bool opened = OpenFixture("v1\\engine_v1.dll", &v1, &err) &&
                        OpenFixture("v2\\engine_v2.dll", &v2, &err);
    EXPECT_TRUE(opened) << err.message;
    if (opened) {
        CheckMigratesHp(&v1, &v2, false);
    }
    EXPECT_TRUE(engine_instance_close(&v2, &err)) << err.message;
    EXPECT_TRUE(engine_instance_close(&v1, &err)) << err.message;
}

TEST(DllMigration, MigratesAfterTheSourceUnloads)
{
    EngineInstance v1 = {}, v2 = {};
    Error err = {};
    const bool opened = OpenFixture("v1\\engine_v1.dll", &v1, &err) &&
                        OpenFixture("v2\\engine_v2.dll", &v2, &err);
    EXPECT_TRUE(opened) << err.message;
    if (opened) {
        CheckMigratesHp(&v1, &v2, true);
    }
    EXPECT_TRUE(engine_instance_close(&v2, &err)) << err.message;
    EXPECT_TRUE(engine_instance_close(&v1, &err)) << err.message;
}

TEST(DllMigration, RejectsTheBadCandidateAndKeepsV1)
{
    EngineInstance v1 = {}, bad = {};
    Error err = {};
    const bool opened = OpenFixture("v1\\engine_v1.dll", &v1, &err) &&
                        OpenFixture("bad\\engine_bad.dll", &bad, &err);
    EXPECT_TRUE(opened) << err.message;
    if (opened) {
        EXPECT_FALSE(migrate_block(&v1.layout, &v1.block, &bad.layout, &bad.block, &err));
        EXPECT_STREQ("layouts are incompatible", err.message);
        int32_t hp = 0, ammo = 0;
        ReadValues(&v1, &hp, &ammo);
        EXPECT_EQ(37, hp);
        ReadValues(&bad, &hp, &ammo);
        EXPECT_EQ(0, hp);
        EXPECT_EQ(12, ammo);
    }
    EXPECT_TRUE(engine_instance_close(&bad, &err)) << err.message;
    EXPECT_TRUE(engine_instance_close(&v1, &err)) << err.message;
}
```

From `memorymigration\memory_test`, set `ENGINE_TEST_DIR` as in §4.1, build **Debug | x64**, and run `..\x64\Debug\memory_test.exe --gtest_filter=DllMigration.*` (or select that group in Test Explorer with the fixture settings enabled). Expect three passes: V2 reads `hp = 37` and `ammo = 12` through its own code; planning works after V1's code is gone; and the `u32` candidate is refused while V1 still reads `37`. If `OpenFixture` fails, read the reported path and error first. If a fixed-layout refusal appears, regenerate the `.inc` files and rebuild the DLLs with the live hook from §5.3.

**Predict, then verify.** From `memorymigration\memory_test`, repeat the V2 `cl /LD` command from §5.1 with one extra flag: `/DENGINE_WORDS=1`. Keep `/DPLAYER_HAS_AMMO` so V2 still initializes `ammo` to `12`. What destination offset should the planner use now? Set a breakpoint in `migrate_block` after `build_copy_plan`, run `DllMigration.MigratesHpIntoV2`, and inspect `ops[0].dest_offset` before the copy.

> [!question]- Answer
> V2's `Player` now starts at block byte `12` (`0x0C`), like V1's. Add the unchanged `hp` field offset of `4` bytes: the destination is block byte `16` (`0x10`), not byte `20` (`0x14`). The test still passes with `hp = 37` and `ammo = 12`. Rebuild V2 without the extra flag and rerun `DllMigration.*`.

**Keep rollback separate from snapshot lifetime.** `MigratesAfterTheSourceUnloads` proves the metadata and state bytes outlive V1's code. It doesn't make a failed migration recoverable on its own: once V1's code is unloaded, nothing can run V1 again. For a transactional reload, keep V1 loaded while preparing and testing V2. On failure, close only V2's instance; on success, switch the active `(module, block)` pair, then close V1. `RejectsTheBadCandidateAndKeepsV1` is that rule in miniature.

Move on when every suite in `memory_tests` passes. That proves a one-shot attempt migrates or rejects safely under these fixture rules. It doesn't prove a live reload loop or array ownership. Next: [07 · Array migration](07-array-migration-tutorial.md). For a cross-platform comparison of the loader calls, read Microsoft's [Using Run-Time Dynamic Linking](https://learn.microsoft.com/en-us/windows/win32/dlls/using-run-time-dynamic-linking) alongside POSIX [`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html).
