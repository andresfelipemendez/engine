# 01a · Build a copy plan from two layout tables

> [!info] What you'll accomplish
> 📋 **Describe** source and destination fields with layout tables instead of C types.
>
> 🔍 **Match** fields by name, never by position, and turn each match into a byte-level `CopyOp`.
>
> 🛡️ **Reject** a description that would copy the wrong bytes, and publish nothing when you do.

Run the [Step 01 scalar tests](01-first-memory-migration-test.md) first. Use the same `memorymigration/memorymigration.slnx` and **Debug | x64**. No DLLs, generated files, or Windows pages yet.

**Where this fits in migration.** In Step 01 the test picked the correct offsets by naming both private `Player` types. The runtime host can't do that: it accepts descriptions from builds it was never compiled against. Keep `copy_field` as the executor and write the part that decides **which bytes are allowed to move**. Here the tests supply hand-written rows. Step 06 supplies arena-owned snapshots of each DLL's layout to the same planner.

![The planner finds Player by name in the destination, then hp by name, checks they're compatible, and emits a copy from block offset 0 to block offset 4. ammo has no source and is left alone.](diagrams/copy-plan-match.svg)

**How every checkpoint works.** Every function with logic in it is public and gets its own tests. You write a test, add a stub so it compiles, watch an assertion fail, pass it with the simplest code, then write the next test that breaks the shortcut. Work goes **outside in**: `build_copy_plan` is what the host calls, so its tests come first. Each helper appears when `build_copy_plan` needs it, and is test-driven on its own first.

> [!tip] If you transcribed an earlier version of this lesson
> The checkout already has `build_copy_plan` and the private helpers `fits` and `valid_layout`. Save a copy of `memory.c` outside the checkout for comparison. In §2, replace the planner body rather than adding a second definition. Remove the old `valid_layout` before declaring the new one in §3.3. Keep `fits` for now if `describe_game` calls it; [Step 02a](02a-live-layout-tutorial.md) switches that caller to `range_fits`, whose offset is unsigned like the layout's. While rebuilding, run the named checkpoints rather than expecting later `LiveLayout` tests to pass against an unfinished planner.

## 1. Describe the layouts

Add `memorymigration/memory/engine_api.h` to the `memory` project. These types describe the shape of a block from the outside. A field's offset is relative to its region, and a region's offset is relative to the block. A kind isn't a size: `i32` and `u32` are both four bytes but mean different things.

```c file:memorymigration/memory/engine_api.h
#ifndef ENGINE_API_H
#define ENGINE_API_H
#include <stdint.h>

enum { STORAGE_I32 = 1, STORAGE_U32 = 2 };

typedef struct {
    const char *name;
    uint32_t kind;
    uint64_t offset, size, alignment;
} FieldLayout;

typedef struct {
    const char *name;
    uint32_t field_count;
    uint64_t offset, size, alignment;
    const FieldLayout *fields;
} RegionLayout;

typedef struct {
    uint64_t block_size, block_alignment;
    uint32_t region_count;
    const RegionLayout *regions;
} EngineLayout;
#endif
```

The offsets are `uint64_t`, not `size_t`, because a layout crosses the boundary between builds and must mean the same thing in both. The planner converts to `size_t` only after validating the ranges (§3).

In `memorymigration/memory/memory.h`, include `engine_api.h`. Every declaration in this lesson goes inside its existing `extern "C"` block, after `copy_field`.

Put the shared fixtures after the scalar tests in `memorymigration/memory_test/test.cpp`. In the current checkout, replace the old planner block (from the `PlanPlayerV1` typedef through `TEST(CopyPlan, MovesOnlyHp)`) rather than appending duplicate types and a duplicate test. Keep the `CheckGameSlot` helper and later tests. `offsetof` ([C99 §7.17](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)) measures where the compiler put each member, so the rows describe the real structs. `PlayerLayout` wraps a field table in a one-region layout, which most tests need.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing MemoryInit and ScalarMigration tests)

typedef struct { int32_t hp; } PlanPlayerV1;
typedef struct { int32_t ammo, hp; } PlanPlayerV2;
typedef struct { int32_t ammo, armor, hp; } PlanPlayerV3;

static const FieldLayout kV1Fields[] = {
    { .name = "hp", .kind = STORAGE_I32, .offset = offsetof(PlanPlayerV1, hp),
      .size = sizeof(int32_t), .alignment = alignof(int32_t) },
};
static const FieldLayout kV2Fields[] = {
    { .name = "ammo", .kind = STORAGE_I32, .offset = offsetof(PlanPlayerV2, ammo),
      .size = sizeof(int32_t), .alignment = alignof(int32_t) },
    { .name = "hp", .kind = STORAGE_I32, .offset = offsetof(PlanPlayerV2, hp),
      .size = sizeof(int32_t), .alignment = alignof(int32_t) },
};

/* Fills *region with one "Player" region at block offset 0 and returns a layout whose block is exactly that region. */
static EngineLayout PlayerLayout(RegionLayout *region, const FieldLayout *fields,
                                 uint32_t field_count, uint64_t size)
{
    const RegionLayout player = {
        .name = "Player", .field_count = field_count, .offset = 0,
        .size = size, .alignment = alignof(int32_t), .fields = fields,
    };
    *region = player;
    const EngineLayout layout = {
        .block_size = size, .block_alignment = alignof(int32_t),
        .region_count = 1, .regions = region,
    };
    return layout;
}
```

## 2. Start from the outside: `build_copy_plan`

```c file:memorymigration/memory/memory.h
/* Fills ops with one copy per field that both layouts name, or returns false and sets *count = 0. */
bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count);
```

Add the stub to `memory.c`. It sets `*count = 0` on every path. The caller must never run operations from a plan that failed.

```c file:memorymigration/memory/memory.c
// ... (your existing copy_field)

bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    (void)source;
    (void)destination;
    (void)ops;
    (void)limit;
    *count = 0;
    return false;
}
```

The first test plans the copy, checks the operation **before** running it (so a planning bug and a copy bug look different), then runs it with Step 01's `copy_field`:

```c file:memorymigration/memory_test/test.cpp
// ... (fixtures and PlayerLayout)

TEST(CopyPlan, MovesOnlyHp)
{
    RegionLayout source_region, destination_region;
    const EngineLayout source = PlayerLayout(&source_region, kV1Fields, 1, sizeof(PlanPlayerV1));
    const EngineLayout destination = PlayerLayout(&destination_region, kV2Fields, 2,
                                                  sizeof(PlanPlayerV2));
    CopyOp op = {};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source, &destination, &op, 1, &count));
    ASSERT_EQ(1u, count);
    EXPECT_EQ(offsetof(PlanPlayerV1, hp), op.src_offset);
    EXPECT_EQ(offsetof(PlanPlayerV2, hp), op.dest_offset);
    EXPECT_EQ(sizeof(int32_t), op.size);

    PlanPlayerV1 source_player = { .hp = 37 };
    PlanPlayerV2 destination_player = { .ammo = 12, .hp = 0 };
    const MemoryBlock from = { .base = (unsigned char *)&source_player, .capacity = sizeof(source_player) };
    const MemoryBlock to = { .base = (unsigned char *)&destination_player, .capacity = sizeof(destination_player) };
    ASSERT_TRUE(copy_field(&from, &to, op));
    EXPECT_EQ(37, destination_player.hp);
    EXPECT_EQ(12, destination_player.ammo);
}
```

> [!failure] Red
> `build_copy_plan` returns `false`.

> [!success] Green
> Fake it with the numbers the test expects (on x64, `hp` is at byte 4 of `PlanPlayerV2`).

```c file:memorymigration/memory/memory.c
bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    (void)source;
    (void)destination;
    (void)limit;
    ops[0] = (CopyOp){ .src_offset = 0, .dest_offset = 4, .size = 4 };
    *count = 1;
    return true;
}
```

### 2.1 Read the offset from the destination's row

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan tests)

TEST(CopyPlan, UsesTheDestinationRowsOffset)
{
    const FieldLayout v3_fields[] = {
        { .name = "ammo", .kind = STORAGE_I32, .offset = offsetof(PlanPlayerV3, ammo),
          .size = sizeof(int32_t), .alignment = alignof(int32_t) },
        { .name = "armor", .kind = STORAGE_I32, .offset = offsetof(PlanPlayerV3, armor),
          .size = sizeof(int32_t), .alignment = alignof(int32_t) },
        { .name = "hp", .kind = STORAGE_I32, .offset = offsetof(PlanPlayerV3, hp),
          .size = sizeof(int32_t), .alignment = alignof(int32_t) },
    };
    RegionLayout source_region, destination_region;
    const EngineLayout source = PlayerLayout(&source_region, kV1Fields, 1, sizeof(PlanPlayerV1));
    const EngineLayout destination = PlayerLayout(&destination_region, v3_fields, 3,
                                                  sizeof(PlanPlayerV3));
    CopyOp op = {};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source, &destination, &op, 1, &count));
    ASSERT_EQ(1u, count);
    EXPECT_EQ(offsetof(PlanPlayerV3, hp), op.dest_offset);
}
```

> [!failure] Red
> `dest_offset` is `4`; `hp` is at byte `8` in `PlanPlayerV3`.

> [!success] Green
> Read the rows. Notice the shortcut: in both tests so far, `hp` is the **last** destination row. Use exactly that, and nothing smarter.

```c file:memorymigration/memory/memory.c
bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    (void)limit;
    *count = 0;
    const RegionLayout *source_region = &source->regions[0];
    const RegionLayout *destination_region = &destination->regions[0];
    const FieldLayout *source_field = &source_region->fields[0];
    /* Hack: hp happens to be the last destination row in both tests so far. */
    const FieldLayout *destination_field =
        &destination_region->fields[destination_region->field_count - 1];
    /* A field offset is relative to its region; add the region's offset to get a block offset. */
    ops[0] = (CopyOp){
        .src_offset = (size_t)(source_region->offset + source_field->offset),
        .dest_offset = (size_t)(destination_region->offset + destination_field->offset),
        .size = (size_t)source_field->size,
    };
    *count = 1;
    return true;
}
```

It passes both tests and is obviously wrong, which is the point. A hack that survives your tests tells you which test is missing.

### 2.2 Find the field by name

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan tests)

TEST(CopyPlan, FindsHpWhenDescriptorOrderChanges)
{
    /* Same struct, rows listed in the other order: hp is no longer the last row. */
    const FieldLayout reordered[] = { kV2Fields[1], kV2Fields[0] };
    RegionLayout source_region, destination_region;
    const EngineLayout source = PlayerLayout(&source_region, kV1Fields, 1, sizeof(PlanPlayerV1));
    const EngineLayout destination = PlayerLayout(&destination_region, reordered, 2,
                                                  sizeof(PlanPlayerV2));
    CopyOp op = {};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source, &destination, &op, 1, &count));
    ASSERT_EQ(1u, count);
    EXPECT_EQ(offsetof(PlanPlayerV2, hp), op.dest_offset);
}
```

> [!failure] Red
> `dest_offset` is `0`: the last row now describes `ammo`. Both offsets are inside the struct, so no bounds check could catch this; only the name can.

`build_copy_plan` needs "the destination row called `hp`". That's its own function:

```c file:memorymigration/memory/memory.h
/* The field called name in region, or NULL. */
const FieldLayout *find_field(const RegionLayout *region, const char *name);
```

Stub: return `NULL`. These tests build one region by hand, with no layout around it.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan tests)

TEST(FindField, FindsTheOnlyField)
{
    const RegionLayout region = {
        .name = "Player", .field_count = 1, .offset = 0, .size = 4, .alignment = 4,
        .fields = kV1Fields,
    };
    EXPECT_EQ(&kV1Fields[0], find_field(&region, "hp"));
}
```

> [!failure] Red
> `NULL`.

> [!success] Green
> Fake it: `return &region->fields[0];`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing FindField test)

TEST(FindField, FindsALaterField)
{
    const RegionLayout region = {
        .name = "Player", .field_count = 2, .offset = 0, .size = 8, .alignment = 4,
        .fields = kV2Fields,
    };
    EXPECT_EQ(&kV2Fields[1], find_field(&region, "hp"));
}
```

> [!failure] Red
> It returns the `ammo` row.

> [!success] Green
> Search, comparing spellings. Add `#include <string.h>` to `memory.c` if it isn't there. Rerun `FindField.*`.

```c file:memorymigration/memory/memory.c
const FieldLayout *find_field(const RegionLayout *region, const char *name)
{
    for (uint32_t i = 0; i < region->field_count; ++i) {
        const FieldLayout *field = &region->fields[i];
        /* Compare spellings: each build stores its names at different addresses. */
        if (strcmp(field->name, name) == 0) {
            return field;
        }
    }
    return NULL;
}
```

Two pins, both passing:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing FindField tests)

TEST(FindField, ReturnsNullForAMissingName)
{
    const RegionLayout region = {
        .name = "Player", .field_count = 2, .offset = 0, .size = 8, .alignment = 4,
        .fields = kV2Fields,
    };
    EXPECT_EQ(nullptr, find_field(&region, "armor"));
}

TEST(FindField, ComparesSpellingsNotAddresses)
{
    const RegionLayout region = {
        .name = "Player", .field_count = 2, .offset = 0, .size = 8, .alignment = 4,
        .fields = kV2Fields,
    };
    /* Same letters as the row's "hp", stored at a different address. */
    char name[] = "hp";
    EXPECT_EQ(&kV2Fields[1], find_field(&region, name));
}
```

Mutation check for the second: replace `strcmp(field->name, name) == 0` with `field->name == name`. The test fails, because `name` lives in a stack array and the row's `"hp"` is a string literal elsewhere. In Step 06 the two layouts come from two different DLLs, so the addresses never match. Restore `strcmp` ([C99 §7.21.4.2](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)).

> [!success] Green (`CopyPlan.FindsHpWhenDescriptorOrderChanges`)
> Replace the hack with a lookup. `find_field` can return `NULL`, and the very next line dereferences the result, so refuse that case now (returning `false` for the moment).

```c file:memorymigration/memory/memory.c
    const FieldLayout *destination_field = find_field(destination_region, source_field->name);
    /* find_field may say "not found"; ops[0] below would dereference NULL. */
    if (destination_field == NULL) {
        return false;
    }
```

Rerun `CopyPlan.*` and `FindField.*`.

### 2.3 Refuse a match that means something else

```c file:memorymigration/memory_test/test.cpp
// ... (your existing FindField tests)

TEST(CopyPlan, RejectsSameSizeKindMismatch)
{
    FieldLayout bad[] = { kV2Fields[0], kV2Fields[1] };
    /* Size still matches; meaning does not. */
    bad[1].kind = STORAGE_U32;
    RegionLayout source_region, destination_region;
    const EngineLayout source = PlayerLayout(&source_region, kV1Fields, 1, sizeof(PlanPlayerV1));
    const EngineLayout destination = PlayerLayout(&destination_region, bad, 2, sizeof(PlanPlayerV2));
    CopyOp op = {};
    size_t count = 1;
    EXPECT_FALSE(build_copy_plan(&source, &destination, &op, 1, &count));
    EXPECT_EQ(0u, count);
}
```

`count` starts at `1` so the test proves the planner **reset** it.

> [!failure] Red
> The planner returns `true`: same name, same width, so it copies. But an `i32` value of `-1` would arrive as `u32` `4294967295`.

```c file:memorymigration/memory/memory.h
/* True when a and b may be copied into each other byte for byte. */
bool fields_compatible(const FieldLayout *a, const FieldLayout *b);
```

Stub: return `false`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan tests)

TEST(FieldsCompatible, AcceptsTheSameKindAndSize)
{
    EXPECT_TRUE(fields_compatible(&kV1Fields[0], &kV2Fields[1]));
}
```

> [!failure] Red
> `false`.

> [!success] Green
> Fake it: `return true;`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing FieldsCompatible test)

TEST(FieldsCompatible, RejectsADifferentKind)
{
    FieldLayout unsigned_hp = kV2Fields[1];
    unsigned_hp.kind = STORAGE_U32;
    EXPECT_FALSE(fields_compatible(&kV1Fields[0], &unsigned_hp));
}
```

> [!failure] Red
> `true`.

> [!success] Green
> `return a->kind == b->kind;`

```c file:memorymigration/memory_test/test.cpp
// ... (your existing FieldsCompatible tests)

TEST(FieldsCompatible, RejectsADifferentSize)
{
    FieldLayout wide_hp = kV2Fields[1];
    wide_hp.size = 8;
    EXPECT_FALSE(fields_compatible(&kV1Fields[0], &wide_hp));
}
```

> [!failure] Red
> Same kind, so `true`, even though copying 4 bytes into an 8-byte field leaves half of it stale.

> [!success] Green
> Require both. Rerun `FieldsCompatible.*`.

```c file:memorymigration/memory/memory.c
bool fields_compatible(const FieldLayout *a, const FieldLayout *b)
{
    /* Same width isn't enough: i32 and u32 are both 4 bytes but mean different things. */
    return a->kind == b->kind && a->size == b->size;
}
```

> [!success] Green (`CopyPlan.RejectsSameSizeKindMismatch`)
> After the `NULL` check in `build_copy_plan`, add `if (!fields_compatible(source_field, destination_field)) { return false; }`. `*count` is already `0` from the first line.

### 2.4 A removed field is not an error

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan tests)

TEST(CopyPlan, SkipsAFieldTheDestinationRemoved)
{
    /* V2 dropped hp entirely: nothing to copy is a valid, empty plan. */
    const FieldLayout ammo_only[] = { kV2Fields[0] };
    RegionLayout source_region, destination_region;
    const EngineLayout source = PlayerLayout(&source_region, kV1Fields, 1, sizeof(PlanPlayerV1));
    const EngineLayout destination = PlayerLayout(&destination_region, ammo_only, 1, sizeof(int32_t));
    CopyOp op = {};
    size_t count = 1;
    EXPECT_TRUE(build_copy_plan(&source, &destination, &op, 1, &count));
    EXPECT_EQ(0u, count);
}
```

> [!failure] Red
> `false`: §2.2's guard treats "not found" as failure.

> [!success] Green
> Change that guard's `return false;` to `return true;`. `*count` is still `0`, so the result is an empty plan.

**Why this is the right rule.** Builds change. A field V2 deleted has nowhere to go, and V2's engine never reads it, so dropping it is safe. What isn't safe is a field that exists on both sides but can't hold the same bytes, which is why §2.3 fails and this test succeeds.

## 3. Refuse a description that points outside its own memory

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan tests)

TEST(CopyPlan, RejectsAFieldOutsideItsRegion)
{
    FieldLayout bad[] = { kV2Fields[0], kV2Fields[1] };
    /* Starts exactly at the region's end: zero bytes left for hp. */
    bad[1].offset = sizeof(PlanPlayerV2);
    RegionLayout source_region, destination_region;
    const EngineLayout source = PlayerLayout(&source_region, kV1Fields, 1, sizeof(PlanPlayerV1));
    const EngineLayout destination = PlayerLayout(&destination_region, bad, 2, sizeof(PlanPlayerV2));
    CopyOp op = {};
    size_t count = 1;
    EXPECT_FALSE(build_copy_plan(&source, &destination, &op, 1, &count));
    EXPECT_EQ(0u, count);
}
```

> [!failure] Red
> The planner returns `true` with `dest_offset = 8`: four bytes past the end of an 8-byte `Player`. `copy_field` would catch it if the destination block were exactly 8 bytes. In a real block `Player` sits in the middle, so those 4 bytes belong to the next region. The planner has to reject the description itself.

A layout can be wrong in a dozen ways. Checking them all is one function, `valid_layout`, built rule by rule. Two smaller helpers come first.

### 3.1 `range_fits`: is `[offset, offset + size)` inside `[0, limit)`?

![Capacity 8, offset 6: the accessible range is bytes 6 and 7. 8 − 6 leaves 2 bytes, so a 2-byte range fits and a 4-byte range does not.](diagrams/copy-range.svg)

This is the same question Step 01's `copy_field` answers for a `CopyOp`, asked here about a description.

```c file:memorymigration/memory/memory.h
/* True when [offset, offset + size) lies inside [0, limit). */
bool range_fits(uint64_t offset, uint64_t size, uint64_t limit);
```

Stub: return `false`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan tests)

TEST(RangeFits, AcceptsARangeInside)
{
    EXPECT_TRUE(range_fits(0, 4, 8));
}
```

> [!failure] Red
> `false`.

> [!success] Green
> Fake it: `return true;`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing RangeFits tests)

TEST(RangeFits, RejectsARangeThatRunsPastTheLimit)
{
    EXPECT_FALSE(range_fits(6, 4, 8));
}
```

> [!failure] Red
> `true`.

> [!success] Green
> The obvious version: `return offset + size <= limit;`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing RangeFits tests)

TEST(RangeFits, RejectsARangeWhoseEndWrapsAround)
{
    /* UINT64_MAX + 2 wraps to 1, which looks like it fits in 8. */
    EXPECT_FALSE(range_fits(UINT64_MAX, 2, 8));
}
```

> [!failure] Red
> `true`. Unsigned addition wraps around: `UINT64_MAX + 2` is `1` ([C99 §6.2.5p9](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)), and `1 <= 8`. A corrupted offset passes the check.

> [!success] Green
> Never add. Check the start, then subtract, which can't wrap once the start is known to be in range. Rerun `RangeFits.*`.

```c file:memorymigration/memory/memory.c
bool range_fits(uint64_t offset, uint64_t size, uint64_t limit)
{
    /* Check the start first, so limit - offset below can't wrap around. */
    if (offset > limit) {
        return false;
    }
    const uint64_t bytes_remaining = limit - offset;
    return size <= bytes_remaining;
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing RangeFits tests)

TEST(RangeFits, AcceptsARangeEndingExactlyAtTheLimit)
{
    EXPECT_TRUE(range_fits(4, 4, 8));
}
```

It passes: `4 <= 8 - 4`. An off-by-one here (`<` instead of `<=`) would reject every field that ends exactly at its region's end, which is most last fields.

### 3.2 `storage_size`: what width does a kind mean?

```c file:memorymigration/memory/memory.h
/* Bytes a field of this kind occupies, or 0 for an unknown kind. */
uint64_t storage_size(uint32_t kind);
```

Stub: return `0`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing RangeFits tests)

TEST(StorageSize, IsFourBytesForI32)
{
    EXPECT_EQ(4u, storage_size(STORAGE_I32));
}
```

> [!failure] Red
> `0`.

> [!success] Green
> Fake it: `return 4;`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing StorageSize test)

TEST(StorageSize, IsZeroForAnUnknownKind)
{
    EXPECT_EQ(0u, storage_size(0));
    EXPECT_EQ(0u, storage_size(99));
}
```

> [!failure] Red
> `4` for kinds that don't exist.

> [!success] Green
> One `case` per kind. `0` doubles as "unknown", since no real kind has width 0. Rerun `StorageSize.*`.

```c file:memorymigration/memory/memory.c
uint64_t storage_size(uint32_t kind)
{
    switch (kind) {
    case STORAGE_I32: return sizeof(int32_t);
    case STORAGE_U32: return sizeof(uint32_t);
    default: return 0;
    }
}
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing StorageSize tests)

TEST(StorageSize, IsFourBytesForU32)
{
    EXPECT_EQ(4u, storage_size(STORAGE_U32));
}
```

It passes. Adding `i16` later means one `case` here and one row in Step 05's type table.

### 3.3 `valid_layout`: every rule, one test each

![valid_layout's rules in three levels: the layout (size fits size_t, a region count has an array), each region (name, fits the block, unique name, a field count has an array), each field (name, known kind, size matches the kind, fits the region, unique name).](diagrams/valid-layout.svg)

**Predict:** why must `name != NULL` be checked *before* "name unique"? (The uniqueness check calls `strcmp`, which would follow a null pointer.)

```c file:memorymigration/memory/memory.h
/* True when every region and field is complete, unique, and inside its container. */
bool valid_layout(const EngineLayout *layout);
```

Stub: return `false`. Each test starts from one valid layout and breaks exactly one thing. `LayoutUnderTest` keeps the rows, the region and the layout together, so a test can change any of them in place.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing StorageSize tests)

/* A valid two-field layout each ValidLayout test copies and breaks one way. */
struct LayoutUnderTest {
    FieldLayout fields[2];
    RegionLayout region;
    EngineLayout layout;
};

static void MakeValid(LayoutUnderTest *t)
{
    t->fields[0] = kV2Fields[0];
    t->fields[1] = kV2Fields[1];
    t->layout = PlayerLayout(&t->region, t->fields, 2, sizeof(PlanPlayerV2));
}

TEST(ValidLayout, AcceptsAWellFormedLayout)
{
    LayoutUnderTest t;
    MakeValid(&t);
    EXPECT_TRUE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `false`.

> [!success] Green
> Fake it: `return true;`.

Now one test per rule. Each one fails against the previous step's code, and each green step adds exactly one check. The checks go in the order of the diagram: the layout first, then a loop over regions, then a loop over fields inside it.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsARegionCountWithoutRegions)
{
    LayoutUnderTest t;
    MakeValid(&t);
    t.layout.regions = NULL;
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsARegionCountWithoutRegions` gets `true`: the fake never checks the array pointer.

> [!success] Green
> Replace the fake with the layout-level checks, then rerun `ValidLayout.*`:

```c file:memorymigration/memory/memory.c
bool valid_layout(const EngineLayout *layout)
{
    /* shortcut: only reachable where size_t is 32 bits; no x64 test can make it fail. */
    if (layout->block_size > SIZE_MAX) {
        return false;
    }
    /* A count with no array would send the loop below through a null pointer. */
    if (layout->region_count != 0 && layout->regions == NULL) {
        return false;
    }
    return true;
}
```

The `SIZE_MAX` line comes without a test, and the lesson says so: on x64, `size_t` and `uint64_t` are the same width, so no value can fail it. It exists so that the planner's `(size_t)` casts are safe on a 32-bit build too.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsARegionOutsideTheBlock)
{
    LayoutUnderTest t;
    MakeValid(&t);
    t.region.offset = 4;
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsARegionOutsideTheBlock` gets `true`: the array exists, but the region's end lies past the block.

> [!success] Green
> Loop over the regions before `return true;`:

```c file:memorymigration/memory/memory.c
    for (uint32_t i = 0; i < layout->region_count; ++i) {
        const RegionLayout *region = &layout->regions[i];
        if (!range_fits(region->offset, region->size, layout->block_size)) {
            return false;
        }
    }
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsARegionWithoutAName)
{
    LayoutUnderTest t;
    MakeValid(&t);
    t.region.name = NULL;
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsARegionWithoutAName` gets `true`: the region's byte range still fits.

> [!success] Green
> First thing in the region loop: `if (region->name == NULL) { return false; }`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsTwoRegionsWithTheSameName)
{
    LayoutUnderTest t;
    MakeValid(&t);
    RegionLayout twins[] = { t.region, t.region };
    twins[1].offset = sizeof(PlanPlayerV2);
    t.layout.regions = twins;
    t.layout.region_count = 2;
    t.layout.block_size = 2 * sizeof(PlanPlayerV2);
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsTwoRegionsWithTheSameName` gets `true`: both regions have a name and both fit.

> [!success] Green
> After the `range_fits` check, compare against every earlier region. Two regions called `Player` would make "match by name" ambiguous.

```c file:memorymigration/memory/memory.c
        /* Each name must pick exactly one region, or matching by name is ambiguous. */
        for (uint32_t k = 0; k < i; ++k) {
            if (strcmp(region->name, layout->regions[k].name) == 0) {
                return false;
            }
        }
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsAFieldCountWithoutFields)
{
    LayoutUnderTest t;
    MakeValid(&t);
    t.region.fields = NULL;
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsAFieldCountWithoutFields` gets `true`: the current code doesn't look at the field table.

> [!success] Green
> Still inside the region loop: `if (region->field_count != 0 && region->fields == NULL) { return false; }`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsAFieldOutsideItsRegion)
{
    LayoutUnderTest t;
    MakeValid(&t);
    t.fields[1].offset = sizeof(PlanPlayerV2);
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsAFieldOutsideItsRegion` gets `true`: the region fits but the field doesn't.

> [!success] Green
> Add the field loop at the end of the region loop. A field is measured against its **region**, not the block: a field that spills out of `Player` lands in someone else's bytes even if it's still inside the block.

```c file:memorymigration/memory/memory.c
        for (uint32_t j = 0; j < region->field_count; ++j) {
            const FieldLayout *field = &region->fields[j];
            if (!range_fits(field->offset, field->size, region->size)) {
                return false;
            }
        }
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsAFieldWithoutAName)
{
    LayoutUnderTest t;
    MakeValid(&t);
    t.fields[1].name = NULL;
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsAFieldWithoutAName` gets `true`: the range check doesn't read names.

> [!success] Green
> First thing in the field loop: `if (field->name == NULL) { return false; }`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsTwoFieldsWithTheSameName)
{
    LayoutUnderTest t;
    MakeValid(&t);
    t.fields[0].name = "hp";
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsTwoFieldsWithTheSameName` gets `true`: the names exist, but nobody checks that they're distinct.

> [!success] Green
> At the end of the field loop, add the same comparison as for regions, against `region->fields[k].name` for every `k < j`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsAnUnknownKind)
{
    LayoutUnderTest t;
    MakeValid(&t);
    t.fields[1].kind = 99;
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsAnUnknownKind` gets `true`: kind `99` has no meaning, but its range still fits.

> [!success] Green
> After the name check in the field loop:

```c file:memorymigration/memory/memory.c
            const uint64_t expected_size = storage_size(field->kind);
            if (expected_size == 0) {
                return false;
            }
```

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(ValidLayout, RejectsASizeThatDoesNotMatchItsKind)
{
    LayoutUnderTest t;
    MakeValid(&t);
    /* A 2-byte i32 still fits in the region; only the kind rule catches it. */
    t.fields[1].size = 2;
    EXPECT_FALSE(valid_layout(&t.layout));
}
```

> [!failure] Red
> `ValidLayout.RejectsASizeThatDoesNotMatchItsKind` gets `true`: the kind is known, but the declared size doesn't match it.

> [!success] Green
> Insert the size check right after the unknown-kind check. Rerun `ValidLayout.*`.

```c file:memorymigration/memory/memory.c
            /* The kind fixes the width; any other size means the row is corrupt. */
            if (field->size != expected_size) {
                return false;
            }
```

Every one of those ten tests failed first: each broken layout was accepted by the code from the step before. The `NULL` tests are safe reds because the code that would follow those pointers didn't exist yet when each test ran.

> [!success] Green (`CopyPlan.RejectsAFieldOutsideItsRegion`)
> In `build_copy_plan`, right after `*count = 0;`, validate both layouts before reading them:

```c file:memorymigration/memory/memory.c
    if (!valid_layout(source) || !valid_layout(destination)) {
        return false;
    }
```

**Why this makes the casts safe.** Once both layouts pass, every region fits inside its block and every field inside its region. So `region.offset + field.offset + field.size <= block_size`, which fits in `size_t`. The `(size_t)` casts in `ops[0]` can't truncate, and the sum can't overflow.

## 4. More than one region

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ValidLayout tests)

TEST(CopyPlan, MatchesTwoRegionsByName)
{
    const size_t word = sizeof(int32_t);
    const RegionLayout source_regions[] = {
        { .name = "Player", .field_count = 1, .offset = 0,
          .size = word, .alignment = alignof(int32_t), .fields = kV1Fields },
        { .name = "Enemy", .field_count = 1, .offset = word,
          .size = word, .alignment = alignof(int32_t), .fields = kV1Fields },
    };
    /* Same regions at the same offsets, listed in the other order. */
    const RegionLayout destination_regions[] = { source_regions[1], source_regions[0] };
    const EngineLayout source = {
        .block_size = 2 * word, .block_alignment = alignof(int32_t),
        .region_count = 2, .regions = source_regions,
    };
    const EngineLayout destination = {
        .block_size = 2 * word, .block_alignment = alignof(int32_t),
        .region_count = 2, .regions = destination_regions,
    };
    CopyOp ops[2] = {};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source, &destination, ops, 2, &count));
    ASSERT_EQ(2u, count);
    EXPECT_EQ(0u, ops[0].src_offset);
    EXPECT_EQ(0u, ops[0].dest_offset);
    EXPECT_EQ(word, ops[1].src_offset);
    EXPECT_EQ(word, ops[1].dest_offset);
}
```

> [!failure] Red
> One operation instead of two: the planner only reads `regions[0]` on each side.

Both regions contain a field called `hp`. Only the **region** name says which `hp` goes where, so regions need the same lookup fields got:

```c file:memorymigration/memory/memory.h
/* The region called name in layout, or NULL. */
const RegionLayout *find_region(const EngineLayout *layout, const char *name);
```

Stub: return `NULL`. Two layouts with two regions are shared by the rest of the lesson:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan tests)

static const RegionLayout kTwoRegions[] = {
    { .name = "Player", .field_count = 1, .offset = 0, .size = 4, .alignment = 4,
      .fields = kV1Fields },
    { .name = "Enemy", .field_count = 1, .offset = 4, .size = 4, .alignment = 4,
      .fields = kV1Fields },
};
static const EngineLayout kTwoRegionLayout = {
    .block_size = 8, .block_alignment = 4, .region_count = 2, .regions = kTwoRegions,
};

TEST(FindRegion, FindsTheFirstRegion)
{
    EXPECT_EQ(&kTwoRegions[0], find_region(&kTwoRegionLayout, "Player"));
}
```

> [!failure] Red
> `NULL`.

> [!success] Green
> Fake it: `return &layout->regions[0];`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing FindRegion test)

TEST(FindRegion, FindsALaterRegion)
{
    EXPECT_EQ(&kTwoRegions[1], find_region(&kTwoRegionLayout, "Enemy"));
}
```

> [!failure] Red
> It returns `Player`.

> [!success] Green
> The same loop as `find_field`, over `layout->regions` and `layout->region_count`. Rerun `FindRegion.*`.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing FindRegion tests)

TEST(FindRegion, ReturnsNullForAMissingName)
{
    EXPECT_EQ(nullptr, find_region(&kTwoRegionLayout, "Boss"));
}
```

It passes.

> [!success] Green (`CopyPlan.MatchesTwoRegionsByName`)
> Replace the body of `build_copy_plan` with two loops: each source region, then each of its fields. Each match appends one operation. Rerun every suite.

```c file:memorymigration/memory/memory.c
bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    *count = 0;
    if (!valid_layout(source) || !valid_layout(destination)) {
        return false;
    }
    size_t n = 0;
    for (uint32_t i = 0; i < source->region_count; ++i) {
        const RegionLayout *source_region = &source->regions[i];
        const RegionLayout *destination_region = find_region(destination, source_region->name);
        /* A region the new build removed has nothing to receive. */
        if (destination_region == NULL) {
            continue;
        }
        for (uint32_t j = 0; j < source_region->field_count; ++j) {
            const FieldLayout *source_field = &source_region->fields[j];
            const FieldLayout *destination_field = find_field(destination_region, source_field->name);
            if (destination_field == NULL) {
                continue;
            }
            if (!fields_compatible(source_field, destination_field)) {
                return false;
            }
            /* Checked before writing: ops[limit] is past the caller's array. */
            if (n == limit) {
                return false;
            }
            /* valid_layout proved both sums stay inside their blocks, so the casts are safe. */
            ops[n] = (CopyOp){
                .src_offset = (size_t)(source_region->offset + source_field->offset),
                .dest_offset = (size_t)(destination_region->offset + destination_field->offset),
                .size = (size_t)source_field->size,
            };
            ++n;
        }
    }
    /* Publish the count last: a failure above leaves *count at 0, so no partial plan runs. */
    *count = n;
    return true;
}
```

Notice what didn't change: the removed-field rule became `continue`, the compatibility check stayed, and `valid_layout` still runs first. The loops only replaced "slot 0" with "every slot".

The `n == limit` check came before its test. Without it, a third match would write `ops[2]` into a two-element array, which is memory corruption rather than an assertion. Pin it, along with the two other rules the loops introduced:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing FindRegion tests)

TEST(CopyPlan, SkipsARegionTheDestinationRemoved)
{
    RegionLayout destination_region;
    const EngineLayout destination = PlayerLayout(&destination_region, kV1Fields, 1, 4);
    CopyOp ops[2] = {};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&kTwoRegionLayout, &destination, ops, 2, &count));
    EXPECT_EQ(1u, count);
}

TEST(CopyPlan, RejectsAPlanLongerThanTheCallersArray)
{
    CopyOp ops[1] = {};
    size_t count = 1;
    /* Two matching fields, room for one operation. */
    EXPECT_FALSE(build_copy_plan(&kTwoRegionLayout, &kTwoRegionLayout, ops, 1, &count));
    EXPECT_EQ(0u, count);
}

TEST(CopyPlan, PublishesNothingWhenALaterFieldIsIncompatible)
{
    FieldLayout unsigned_hp = kV1Fields[0];
    unsigned_hp.kind = STORAGE_U32;
    RegionLayout destination_regions[] = { kTwoRegions[0], kTwoRegions[1] };
    /* Player still matches; Enemy.hp changed kind. */
    destination_regions[1].fields = &unsigned_hp;
    const EngineLayout destination = {
        .block_size = 8, .block_alignment = 4, .region_count = 2, .regions = destination_regions,
    };
    CopyOp ops[2] = {};
    size_t count = 99;
    EXPECT_FALSE(build_copy_plan(&kTwoRegionLayout, &destination, ops, 2, &count));
    EXPECT_EQ(0u, count);
}
```

All three pass. Mutation checks:
- Replace the region `continue` with `return false;`: `SkipsARegionTheDestinationRemoved` fails.
- Move `*count = n;` inside the loop, right after `++n;`: `PublishesNothingWhenALaterFieldIsIncompatible` fails with `count = 1`. `ops[0]` *was* written before `Enemy.hp` failed, and only `*count` stops a caller from running it.

Restore both and rerun everything.

## 5. Predict, then check

Answer before opening the answers, then add each one as a test.

1. Source and destination are the same V2 layout. How many operations, and what are they?
2. The destination has two regions both named `Player`, at different offsets. What does `build_copy_plan` return?
3. The source's `hp` row says `size = 8`, kind `STORAGE_I32`. Which function rejects it, and with what rule?

> [!question]- Answers
> 1. Two: `ammo` 0 → 0 and `hp` 4 → 4, in source order. Identical layouts plan an identity copy.
> 2. `false`, with `count = 0`. `valid_layout` rejects the duplicate region name before any matching starts.
> 3. `valid_layout`, through "size matches its kind": `storage_size(STORAGE_I32)` is 4, not 8. `fields_compatible` never runs.

**What this lesson proved.** The planner matches by name, refuses incompatible matches and malformed layouts, and publishes either a complete plan or nothing. It borrows both layouts only for the duration of the call: a `CopyOp` holds byte offsets and sizes, not pointers. That's why Step 06 can unload a DLL after copying its layout into a host arena and still plan against it.

Move on when every suite passes. [02 · Memory index](02-memory-index-tutorial.md) and [02a · Describe a live block](02a-live-layout-tutorial.md) show where the engine gets the region offsets these fixtures wrote by hand.
