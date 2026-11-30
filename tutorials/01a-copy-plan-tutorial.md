# 01a · Build a copy plan from two layout tables

> [!info] What you'll accomplish
> 📋 **Describe** source and destination fields with layout tables.
>
> 🔍 **Match** compatible fields and reject invalid layouts before copying.

Run the [Step 01 scalar tests](01-first-memory-migration-test.md) first. Use the same `memorymigration/memorymigration.slnx` and **Debug | x64**. No DLLs, generated files, or Windows pages yet.

**Where this fits in migration.** In Step 01 the test picked the correct offsets by naming both private `Player` types. The runtime host can't do that: it has to accept descriptions from builds it wasn't compiled against. Keep `copy_field` as the executor and write the part that decides **which bytes are allowed to move**. Here the caller supplies hand-written rows. Step 06 will supply arena-owned snapshots to the same planner.

## 1. Describe the layouts

Add `memorymigration/memory/engine_api.h` to the `memory` project. These types describe the shape of a block from the outside. A field offset is relative to its region; a region offset is relative to the block. A kind is not a size: `i32` and `u32` are both four bytes but have different meanings in this exercise.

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

In `memorymigration/memory/memory.h`, include `engine_api.h` and add this declaration inside the existing C linkage guards. The caller provides room for `limit` operations. On failure `*count` is zero; don't execute any entries, even if the planner wrote a partial list.

```c file:memorymigration/memory/memory.h
// ... (inside the C linkage guards, after copy_field)

bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count);

// ... (keep the closing C linkage and header guards)
```

## 2. Plan one `Player.hp` copy without a loop

Append the fixture and test below to `memorymigration/memory_test/test.cpp`. The source has one `hp` field; the destination lists `ammo` before `hp`. [`offsetof`](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.17) measures each offset. Inspect the operation before executing it so you can tell a planning bug from a copy bug.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ScalarMigration tests)

typedef struct { int32_t hp; } PlanPlayerV1;
typedef struct { int32_t ammo, hp; } PlanPlayerV2;

static const FieldLayout source_hp = {
    .name = "hp",
    .kind = STORAGE_I32,
    .offset = offsetof(PlanPlayerV1, hp),
    .size = sizeof(int32_t),
    .alignment = alignof(int32_t),
};
static const FieldLayout destination_fields[] = {
    {
        .name = "ammo",
        .kind = STORAGE_I32,
        .offset = offsetof(PlanPlayerV2, ammo),
        .size = sizeof(int32_t),
        .alignment = alignof(int32_t),
    },
    {
        .name = "hp",
        .kind = STORAGE_I32,
        .offset = offsetof(PlanPlayerV2, hp),
        .size = sizeof(int32_t),
        .alignment = alignof(int32_t),
    },
};

static bool PlanPlayer(const FieldLayout *fields, uint32_t field_count,
                       CopyOp *op, size_t *count)
{
    const RegionLayout source_region = {
        .name = "Player",
        .field_count = 1,
        .offset = 0,
        .size = sizeof(PlanPlayerV1),
        .alignment = alignof(PlanPlayerV1),
        .fields = &source_hp,
    };
    const RegionLayout destination_region = {
        .name = "Player",
        .field_count = field_count,
        .offset = 0,
        .size = sizeof(PlanPlayerV2),
        .alignment = alignof(PlanPlayerV2),
        .fields = fields,
    };
    const EngineLayout source_layout = {
        .block_size = sizeof(PlanPlayerV1),
        .block_alignment = alignof(PlanPlayerV1),
        .region_count = 1,
        .regions = &source_region,
    };
    const EngineLayout destination_layout = {
        .block_size = sizeof(PlanPlayerV2),
        .block_alignment = alignof(PlanPlayerV2),
        .region_count = 1,
        .regions = &destination_region,
    };
    return build_copy_plan(&source_layout, &destination_layout, op, 1, count);
}

TEST(CopyPlan, MovesOnlyHp)
{
    CopyOp op = {0};
    size_t count = 0;
    ASSERT_TRUE(PlanPlayer(destination_fields, 2, &op, &count));
    ASSERT_EQ(1u, count);
    EXPECT_EQ(offsetof(PlanPlayerV1, hp), op.src_offset);
    EXPECT_EQ(offsetof(PlanPlayerV2, hp), op.dest_offset);
    EXPECT_EQ(sizeof(int32_t), op.size);

    PlanPlayerV1 source_player = {.hp = 37};
    PlanPlayerV2 destination_player = {.ammo = 12, .hp = 0};
    const MemoryBlock source = {
        .base = (unsigned char *)&source_player,
        .capacity = sizeof(source_player),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_player,
        .capacity = sizeof(destination_player),
    };
    ASSERT_TRUE(copy_field(&source, &destination, op));
    EXPECT_EQ(37, destination_player.hp);
    EXPECT_EQ(12, destination_player.ammo);
}
```

> [!failure] Red
> Append this compiling stub to `memorymigration/memory/memory.c`. Build `memory_tests`, then run `CopyPlan.MovesOnlyHp` in Test Explorer. Expect `ASSERT_TRUE(PlanPlayer(...))` to fail. No bytes have been copied yet.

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

> [!success] Green
> Replace only the stub body with the following. For this fixture, you know where `Player.hp` is in each table. Read the offsets from those slots rather than hard-coding the byte counts or including the `Player` types in the planner. These guards are for the fixture's shape, not general metadata validation.

```c file:memorymigration/memory/memory.c
bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    *count = 0;
    if (limit == 0 || source->region_count != 1 || destination->region_count != 1) {
        return false;
    }
    const RegionLayout *source_region = &source->regions[0];
    const RegionLayout *destination_region = &destination->regions[0];
    if (source_region->field_count != 1 || destination_region->field_count != 2) {
        return false;
    }

    /* This fixture puts hp at source slot 0 and destination slot 1. */
    const FieldLayout *source_field = &source_region->fields[0];
    const FieldLayout *destination_field = &destination_region->fields[1];
    const uint64_t source_block_offset = source_region->offset + source_field->offset;
    const uint64_t destination_block_offset = destination_region->offset + destination_field->offset;
    ops[0] = (CopyOp){
        .src_offset = (size_t)source_block_offset,
        .dest_offset = (size_t)destination_block_offset,
        .size = (size_t)source_field->size,
    };
    *count = 1;
    return true;
}
```

Rebuild and rerun `CopyPlan`. Expect one pass. You can now plan and apply one `Player.hp` copy without a loop. If the destination offset is `0` instead of `4` on x64, inspect the fixture before changing the planner: the destination row must use `offsetof(PlanPlayerV2, hp)`, not `offsetof(PlanPlayerV1, hp)`. Both offsets fit, but byte zero belongs to `ammo` on the destination.

## 3. Make descriptor order irrelevant

Append this case to `test.cpp`. Swap the **metadata rows**, not the struct members. `hp` still occupies the same bytes, but it is no longer at slot 1 in the destination table.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan.MovesOnlyHp test)

TEST(CopyPlan, FindsHpWhenDescriptorOrderChanges)
{
    const FieldLayout reordered[] = {destination_fields[1], destination_fields[0]};
    CopyOp op = {0};
    size_t count = 0;
    ASSERT_TRUE(PlanPlayer(reordered, 2, &op, &count));
    ASSERT_EQ(1u, count);
    EXPECT_EQ(offsetof(PlanPlayerV2, hp), op.dest_offset);
}
```

> [!failure] Red
> Run the new case. Expect the destination-offset assertion to fail: the planner picked slot 1, which now describes `ammo`. Both fields fit, so a bounds check alone cannot catch this mistake.

> [!success] Green
> In `memory.c`, include `<string.h>` if needed. In `build_copy_plan`, replace the temporary slot comment and both field declarations with this lookup. Leave the shape checks and `ops[0]` assignment alone. You need just one search because the source still has one field and there's still one region on each side.

```c file:memorymigration/memory/memory.c
bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    // ... (keep the single-region and field-count checks)

    const FieldLayout *source_field = &source_region->fields[0];
    const FieldLayout *destination_field = NULL;
    for (uint32_t i = 0; i < destination_region->field_count; ++i) {
        const FieldLayout *field = &destination_region->fields[i];
        if (strcmp(source_field->name, field->name) == 0) {
            destination_field = field;
            break;
        }
    }
    if (!destination_field) {
        return false;
    }

    // ... (keep the ops[0] assignment and count publication)
}
```

Rebuild and run `CopyPlan`. Expect two passes. [`strcmp`](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) (C99 §7.21.4.2) compares the contents of names, not the addresses where each build stores them.

## 4. Reject a matching name when the copy would be wrong

Append this test to `test.cpp`. Keep both destination rows so the temporary shape check cannot reject the fixture before the planner sees the mismatch.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan.FindsHpWhenDescriptorOrderChanges test)

TEST(CopyPlan, RejectsSameSizeKindMismatch)
{
    FieldLayout bad[] = {destination_fields[0], destination_fields[1]};
    bad[1].kind = STORAGE_U32;  /* Size still matches; meaning does not. */
    CopyOp op = {0};
    size_t count = 1;
    EXPECT_FALSE(PlanPlayer(bad, 2, &op, &count));
    EXPECT_EQ(0u, count);
}
```

> [!failure] Red
> The planner returns `true` and reports one operation. A matching name and byte width don't make `i32` and `u32` interchangeable.

> [!success] Green
> Replace the `if (!destination_field)` guard with this one, then rerun `CopyPlan`. Expect three passes.

```c file:memorymigration/memory/memory.c
bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    // ... (keep the name lookup loop; replace the missing-field guard)

    if (!destination_field || source_field->kind != destination_field->kind ||
        source_field->size != destination_field->size) {
        return false;
    }

    // ... (keep the ops[0] assignment and count publication)
}
```

Now append this case to `test.cpp`. It checks that the planner rejects the descriptor, without asking `copy_field` to execute the invalid operation.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan.RejectsSameSizeKindMismatch test)

TEST(CopyPlan, RejectsFieldOutsideItsRegion)
{
    FieldLayout bad[] = {destination_fields[0], destination_fields[1]};
    bad[1].offset = sizeof(PlanPlayerV2);  /* Valid end, no room for a field. */
    CopyOp op = {0};
    size_t count = 1;
    EXPECT_FALSE(PlanPlayer(bad, 2, &op, &count));
    EXPECT_EQ(0u, count);
}
```

> [!failure] Red
> The planner again returns `true`. It found the name, but didn't check that the complete field fits.

> [!success] Green
> Add this helper immediately above `build_copy_plan` in `memory.c`. It checks the start before subtracting, just as `copy_field` does.

```c file:memorymigration/memory/memory.c
// ... (your existing copy_field)

static bool fits(uint64_t offset, uint64_t size, uint64_t limit)
{
    /* Check the start before subtracting it from the limit. */
    if (offset > limit) {
        return false;
    }
    const uint64_t bytes_remaining = limit - offset;
    return size <= bytes_remaining;
}

// ... (keep build_copy_plan below the new helper)
```

Then insert these checks before calculating `source_block_offset` and `destination_block_offset`. Verify each region against its block **and** each field against its region. Together these checks prove that the sum of the offsets fits in the block and that the cast to `size_t` is safe. For example, if `Player` starts at block byte `64` and `hp` starts four bytes into `Player`, the copy starts at block byte `68`. First prove that the complete `Player` region fits in the block; then prove that all bytes of `hp` fit within `Player`. A field that crosses the end of its region is invalid even if its bytes would still land somewhere in the block.

```c file:memorymigration/memory/memory.c
bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    // ... (keep the name lookup and kind/size check)

    if (source->block_size > SIZE_MAX || destination->block_size > SIZE_MAX) {
        return false;
    }
    const bool source_region_fits = fits(source_region->offset, source_region->size,
                                         source->block_size);
    const bool destination_region_fits = fits(destination_region->offset,
                                              destination_region->size, destination->block_size);
    if (!source_region_fits || !destination_region_fits) {
        return false;
    }

    const bool source_field_fits = fits(source_field->offset, source_field->size,
                                        source_region->size);
    const bool destination_field_fits = fits(destination_field->offset,
                                             destination_field->size, destination_region->size);
    if (!source_field_fits || !destination_field_fits) {
        return false;
    }

    // ... (keep the ops[0] assignment and count publication)
}
```

Rebuild and run `CopyPlan`: expect four passes. In the last case, the field starts at the end of the region, so zero bytes remain for `hp`.

## 5. Generalize when one region is no longer enough

Append this case to `test.cpp`. The source has two regions and the destination lists them in reverse order. Both regions contain a field called `hp`; the **region name** tells the planner which pair belongs together. You should get two operations, in source traversal order, not a copy to the corresponding table slot.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing CopyPlan.RejectsFieldOutsideItsRegion test)

TEST(CopyPlan, MatchesTwoRegionsByName)
{
    const size_t word = sizeof(int32_t);
    const RegionLayout source_regions[] = {
        {.name = "Player", .field_count = 1, .offset = 0,
         .size = word, .alignment = alignof(int32_t), .fields = &source_hp},
        {.name = "Enemy", .field_count = 1, .offset = word,
         .size = word, .alignment = alignof(int32_t), .fields = &source_hp},
    };
    const RegionLayout destination_regions[] = {source_regions[1], source_regions[0]};
    const EngineLayout source_layout = {
        .block_size = 2 * word, .block_alignment = alignof(int32_t),
        .region_count = 2, .regions = source_regions,
    };
    const EngineLayout destination_layout = {
        .block_size = 2 * word, .block_alignment = alignof(int32_t),
        .region_count = 2, .regions = destination_regions,
    };
    CopyOp ops[2] = {0};
    size_t count = 0;
    ASSERT_TRUE(build_copy_plan(&source_layout, &destination_layout, ops, 2, &count));
    ASSERT_EQ(2u, count);
    EXPECT_EQ(0u, ops[0].src_offset);
    EXPECT_EQ(0u, ops[0].dest_offset);
    EXPECT_EQ(word, ops[1].src_offset);
    EXPECT_EQ(word, ops[1].dest_offset);
}
```

> [!failure] Red
> `MatchesTwoRegionsByName` fails at `ASSERT_TRUE`: the planner still rejects anything but one region. Read the loops below as two separate searches: first match a region by name, then repeat the same field-name search you built in §3 for each field of that region. Each match appends one operation instead of writing to slot zero.

> [!success] Green
> In `memory.c`, keep `fits`. Replace `build_copy_plan` with the two functions below. `valid_layout` brings the range checks together so matching doesn't have to repeat them. It also rejects duplicate names **within one layout**: if two destination regions are called `Player`, `Player.hp` no longer selects a single destination. Having one `Player` in each layout is the match you want. The exercise assumes trusted, readable descriptor arrays and non-overlapping ranges. Before executing a plan, compare the reported block sizes to the actual allocations.

Keep `*count` at zero until matching finishes. If the planner rejects a later descriptor or runs out of operation slots, the caller must not execute the partially written list.

```c file:memorymigration/memory/memory.c
// ... (keep fits above this replacement; remove the previous build_copy_plan)

static bool valid_layout(const EngineLayout *layout)
{
    if (layout->block_size > SIZE_MAX ||
        (layout->region_count && !layout->regions)) {
        return false;
    }
    for (uint32_t i = 0; i < layout->region_count; ++i) {
        const RegionLayout *r = &layout->regions[i];
        if (!r->name || !fits(r->offset, r->size, layout->block_size) ||
            (r->field_count && !r->fields)) {
            return false;
        }
        for (uint32_t k = 0; k < i; ++k) {
            if (strcmp(r->name, layout->regions[k].name) == 0) {
                return false;
            }
        }
        for (uint32_t j = 0; j < r->field_count; ++j) {
            const FieldLayout *f = &r->fields[j];
            if (!f->name || (f->kind != STORAGE_I32 && f->kind != STORAGE_U32) ||
                f->size != sizeof(int32_t) || !fits(f->offset, f->size, r->size)) {
                return false;
            }
            for (uint32_t k = 0; k < j; ++k) {
                if (strcmp(f->name, r->fields[k].name) == 0) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool build_copy_plan(const EngineLayout *source, const EngineLayout *destination,
                     CopyOp *ops, size_t limit, size_t *count)
{
    size_t n = 0;
    *count = 0;
    if (!valid_layout(source) || !valid_layout(destination)) {
        return false;
    }

    for (uint32_t i = 0; i < source->region_count; ++i) {
        const RegionLayout *source_region = &source->regions[i];
        for (uint32_t j = 0; j < destination->region_count; ++j) {
            const RegionLayout *destination_region = &destination->regions[j];
            if (strcmp(source_region->name, destination_region->name) != 0) {
                continue;
            }
            for (uint32_t x = 0; x < source_region->field_count; ++x) {
                const FieldLayout *source_field = &source_region->fields[x];
                for (uint32_t y = 0; y < destination_region->field_count; ++y) {
                    const FieldLayout *destination_field = &destination_region->fields[y];
                    if (strcmp(source_field->name, destination_field->name) != 0) {
                        continue;
                    }
                    if (source_field->kind != destination_field->kind ||
                        source_field->size != destination_field->size || n == limit) {
                        return false;
                    }
                    /* Translate each region-relative field offset to a block offset. */
                    const uint64_t source_block_offset = source_region->offset + source_field->offset;
                    const uint64_t destination_block_offset = destination_region->offset + destination_field->offset;
                    ops[n++] = (CopyOp){
                        .src_offset = (size_t)source_block_offset,
                        .dest_offset = (size_t)destination_block_offset,
                        .size = (size_t)source_field->size,
                    };
                }
            }
        }
    }
    *count = n;
    return true;
}
```

Rebuild and run the `CopyPlan` group. Expect five passes. If the last test produces two operations with swapped destination offsets, check the region-name comparison before looking at the field loop. If `MovesOnlyHp` fails, check that a destination-only field still gets no operation.

**Predict, then verify (optional).** Two destination regions both named `Player` have valid, distinct offsets. Can the planner choose the right region from that name alone? Predict the result, then add that fixture. Pass room for **two** operations so the limit cannot reject it first. Expect `false` and zero published operations. Temporarily disable the region-name uniqueness check and rerun just that case: it should fail because `Player.hp` can now match both regions. Restore the check and rerun the group.

The planner borrows both descriptions only for the duration of the call; `CopyOp` stores byte offsets and sizes, not pointers to rows or strings. These test fixtures stay alive on their own. In [Steps 05–06](05-c-codegen-tutorial.md#5.%20Emit%20the%20tables%20and%20shared%20API), each DLL fills a host-owned arena instead. Check the fill's `Error.message` if it returns `false`; don't call the planner with an unpublished layout.

Move on when the planner finds `hp` after a reorder and rejects a bad description without publishing operations. [02 · Memory index](02-memory-index-tutorial.md) and [02a · Describe a live block](02a-live-layout-tutorial.md) show where the engine gets the region offsets that these fixtures supplied by hand.
