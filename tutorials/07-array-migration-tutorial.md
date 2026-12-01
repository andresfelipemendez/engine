# 07 · Migrate arrays between memory blocks

> [!info] What you'll accomplish
> ➡️ **Copy** the live elements of an inline or arena-backed array.
>
> 🛡️ **Preserve** destination defaults and reject counts that exceed the reserved range.

From the repository root, open `memorymigration/memorymigration.slnx` and select **Debug | x64**. Reuse [`copy_field` from Step 01](01-first-memory-migration-test.md) in `memory.lib` and the existing C++20 Google Test project. For the second fixture, revisit [sub-arenas](02c-sub-arena-tutorial.md). You can run both fixtures without generated schemas or DLLs; the final sections show how they relate to [Step 06](06-dll-migration-tutorial.md).

**Where this fits in migration.** Step 06 moved one scalar and left the candidate's defaults intact. An **inline array** adds a count: copy the shared elements, not the whole destination. An **arena-backed array** adds an indirection: the field stores a reference to elements elsewhere in the block, so copying the reference would point at the wrong destination bytes. Prove each case in a unit test before attempting DLL integration. Start with `i32` elements; strings add a terminator rule that would obscure the first checkpoint.

## 1. Inline arrays: copy elements, not the whole struct

Append the following to `memorymigration/memory_test/test.cpp` in the same Google Test project as [Step 01](01-first-memory-migration-test.md). For the first run set `.size = 0` in the fixture's `CopyOp`: it describes the right locations but no bytes. Add `#include <stdint.h>` with the other includes. Reuse `copy_field` from `memory.lib`; leave `.mem` and the DLLs alone for this checkpoint.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing scalar migration and copy-plan tests)

typedef struct { int32_t scores[2]; } GameV1;
typedef struct { int32_t scores[3]; } GameV2;

TEST(ArrayMigration, PreservesDefaultInNewSlot)
{
    GameV1 source_game = {.scores = {10, 20}};
    GameV2 destination_game = {.scores = {-1, -1, -1}};
    const MemoryBlock source = {
        .base = (unsigned char *)&source_game,
        .capacity = sizeof(source_game),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_game,
        .capacity = sizeof(destination_game),
    };
    /* Only two elements exist in the source; leave the new slot alone. */
    const CopyOp op = {
        .src_offset = offsetof(GameV1, scores),
        .dest_offset = offsetof(GameV2, scores),
        .size = sizeof(source_game.scores),
    };

    ASSERT_TRUE(copy_field(&source, &destination, op));
    EXPECT_EQ(10, destination_game.scores[0]);
    EXPECT_EQ(20, destination_game.scores[1]);
    EXPECT_EQ(-1, destination_game.scores[2]);
}
```

The field description for each version needs the **array offset within the struct**, the **element kind**, the **element stride** in bytes, and the **number of elements**. For a C array, elements are contiguous and the stride is `sizeof(element)` ([C99 §§6.2.5 and 6.5.3.4](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). Use the generated C code to obtain the offset with `offsetof` and the count with `sizeof(array) / sizeof(array[0])` when `array` is the actual member, not a pointer. The host doesn't need `GameV1` or `GameV2` as C types.

For this exercise, explicitly allow a fixed array to grow or shrink: copy `min(source_count, destination_count)` elements, leave new entries initialized, and drop trailing entries if the array shrank. If dropping game data isn't acceptable, reject shrinking instead. A changed element kind is an error even if both kinds occupy four bytes.

For identical scalar elements, the copy can be one `memcpy`. Count elements first, then convert to bytes. Here two `i32` elements at four bytes each mean `2 × 4 = 8` bytes to copy. Before multiplying a general count by a stride, check that the stride is nonzero. Divide `SIZE_MAX` (the largest value `size_t` can hold) by the stride to find how many whole elements its byte count can represent. Reject a larger count before multiplying, then reuse the source and destination bounds checks. For a smaller example, if the byte limit were `15`, three four-byte elements would fit, but four would need `16` bytes. The source array doesn't have a third element to read.

> [!failure] Red
> Build and run `ArrayMigration.PreservesDefaultInNewSlot` in Test Explorer with the zero-byte operation. The destination scores stay at `-1`.

> [!success] Green
> Use `.size = sizeof(source_game.scores)` as shown and rerun. The first two scores change, and the extra slot still has its default. No element loop is needed for contiguous values with identical representations. Before trying it, predict whether a copy sized for the three-element destination reads outside the two-element source. Temporarily use `sizeof(destination_game.scores)` as the byte count and change the copy assertion to `EXPECT_FALSE`. Keep the three destination slots at their original `-1` in the expectations; nothing should be written on rejection. Rerun `ArrayMigration.PreservesDefaultInNewSlot`. Restore the original byte count and success assertions. Kind validation belongs in the later metadata-driven copy planner, not this byte-copy helper.

## 2. Arena-backed arrays: move the contents and rebuild the reference

Once inline arrays work, add the following type to `memorymigration/memory/memory.h` next to `CopyOp` (add `<stdint.h>` with the header's includes). Start with two already-reserved ranges; allocating those ranges is a separate job. A persistent reference stores an offset, not a C pointer. Put it in a shared DLL header later only if the modules need to exchange it directly.

```c file:memorymigration/memory/memory.h
// ... (your existing standard-library includes)
#include <stdint.h>  // Keep this with the other includes.

// ... (your existing type declarations, including CopyOp)

typedef struct {
    uint64_t offset;    /* Start of the elements, relative to the block base. */
    uint64_t count;     /* Live elements. */
    uint64_t capacity;  /* Allocated element slots, not bytes. */
} ArrayRef;

// ... (keep the existing function declarations)
```

Add this declaration inside the C linkage guards in `memory.h`. In `memorymigration/memory/memory.c`, add a matching definition below `copy_field`. For the first run its body casts the four arguments to `void` and returns `false`. The header's `<stdint.h>` also supplies `int32_t` and `SIZE_MAX` to the source.

```c file:memorymigration/memory/memory.h
// ... (inside the C linkage guards, after copy_field)

bool copy_scores(const MemoryBlock *source, const MemoryBlock *destination,
                 ArrayRef source_ref, ArrayRef destination_ref);

// ... (keep the other declarations and closing guards)
```

Append to `memorymigration/memory_test/test.cpp`. The fixture stands in for two blocks with pre-reserved slices. The destination reference is chosen independently; it must not be overwritten with the source offset.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ArrayMigration.PreservesDefaultInNewSlot test)

TEST(ArrayMigration, CopiesLiveScoresToADifferentOffset)
{
    int32_t source_words[] = {0, 10, 20, 99, 0, 0};
    int32_t destination_words[] = {0, 0, 0, -1, -1, -1};
    const MemoryBlock source = {
        .base = (unsigned char *)&source_words, .capacity = sizeof(source_words),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_words, .capacity = sizeof(destination_words),
    };
    const ArrayRef source_ref = {.offset = sizeof(int32_t), .count = 2, .capacity = 3};
    const ArrayRef destination_ref = {.offset = 3 * sizeof(int32_t), .count = 0, .capacity = 3};
    ASSERT_TRUE(copy_scores(&source, &destination, source_ref, destination_ref));
    EXPECT_EQ(10, destination_words[3]);
    EXPECT_EQ(20, destination_words[4]);
    EXPECT_EQ(-1, destination_words[5]);

    /* Same byte ranges still fit, but now the reference is inconsistent. */
    ArrayRef bad = source_ref;
    bad.capacity = 1;
    EXPECT_FALSE(copy_scores(&source, &destination, bad, destination_ref));
}
```

Start with only the successful-copy assertions: leave out the `ArrayRef bad` declaration and the two lines below it. Here the `0` words are placeholders, and `99` is deliberately outside the two live scores. A three-element copy would replace the third destination slot with `99` instead of preserving `-1`.

> [!failure] Red
> Build **Debug | x64** and run `ArrayMigration.CopiesLiveScoresToADifferentOffset` in Test Explorer. It fails at `ASSERT_TRUE`: the stub returns `false` before touching either block.

> [!success] Green
> Replace the stub below `copy_field` with the known-small-offset version below. Rebuild and run both `ArrayMigration` cases: the new test should see `10, 20, -1` in destination slots 3–5.

```c file:memorymigration/memory/memory.c
bool copy_scores(const MemoryBlock *source, const MemoryBlock *destination,
                 ArrayRef source_ref, ArrayRef destination_ref)
{
    const size_t bytes_per_score = sizeof(int32_t);
    /* Copy the live count, not every slot in the source reservation. */
    const size_t scores_to_copy = (size_t)source_ref.count;
    const size_t bytes_to_copy = scores_to_copy * bytes_per_score;
    const CopyOp op = {
        .src_offset = (size_t)source_ref.offset,
        .dest_offset = (size_t)destination_ref.offset,
        .size = bytes_to_copy,
    };
    return copy_field(source, destination, op);
}
```

Restore the last three test lines. They describe the same two live scores but claim the source reservation has only one slot. The underlying C arrays still have room, so the unchecked branch can fail this test without accessing invalid storage.

> [!failure] Red
> Rerun `ArrayMigration.CopiesLiveScoresToADifferentOffset`. `EXPECT_FALSE` fails: `copy_field` checked the block bounds, not the source reservation.

> [!success] Green
> Insert the following checks **after** `bytes_per_score` and **before** the live-count comment, cast, and multiplication. The source must contain its own live count, and the destination must reserve at least that many slots.

```c file:memorymigration/memory/memory.c
bool copy_scores(const MemoryBlock *source, const MemoryBlock *destination,
                 ArrayRef source_ref, ArrayRef destination_ref)
{
    // ... (keep const size_t bytes_per_score = sizeof(int32_t);)

    if (source_ref.count > source_ref.capacity) {
        return false;
    }
    if (source_ref.count > destination_ref.capacity) {
        return false;
    }

    const size_t max_scores_with_representable_byte_count = SIZE_MAX / bytes_per_score;
    if (source_ref.count > max_scores_with_representable_byte_count) {
        return false;
    }
    if (source_ref.offset > SIZE_MAX || destination_ref.offset > SIZE_MAX) {
        return false;
    }

    // ... (keep the cast, bytes_to_copy multiplication, CopyOp initializer, and return)
}
```

Rerun the entire `ArrayMigration` group; expect two passes. If the bad count still succeeds, make sure your reservation checks run **before** `copy_field`. For a variation, keep the valid source reference, make a copy of `destination_ref` with `.capacity` changed to `1`, and add an `EXPECT_FALSE` call with that reference. Predict why it should fail even though the destination block still has room. This checkpoint validates the live copy, not ownership of either reserved range or installation of a destination reference.

For the prototype, use `{0}` as the canonical empty reference, since byte zero is occupied by `Memory`. A reserved array can also have `count == 0` and a nonzero offset and capacity. The declared field metadata says **this field stores an `ArrayRef`**, and describes the element kind, stride, and required alignment. The `ArrayRef` in a live block supplies the current offset, count, and capacity. Neither the reference nor the metadata is enough on its own.

![The test copies scores 10 and 20 from source offset 4 to destination offset 12. It skips source value 99, and the third destination slot stays −1.](diagrams/array-migration.svg)

Trace the brackets before rerunning `ArrayMigration.CopiesLiveScoresToADifferentOffset`: if you copied three scores instead of two, which destination assertion would fail? The third slot at byte `20` (`0x14`) would get `99` instead of `-1`. The test copies eight bytes; it does not yet install the new reference. A full migration can change both **offset** and **capacity**. Copying the source `ArrayRef` as an ordinary field would incorrectly point to byte `4` in the destination instead of byte `12`.

### How the host and DLL cooperate

1. **Read the old reference** using the field offset and shared reference format. If reading generic block bytes, `memcpy` the validated reference bytes into a local `ArrayRef` rather than casting an arbitrary byte address. Check `count <= capacity`. For a nonempty allocation, check the offset, alignment, and that `capacity <= bytes_remaining / stride` before multiplying; also verify the backing range belongs to the owning sub-arena, not just somewhere in the block. The old DLL can expose an ordinary array lookup operation to validate that ownership without the host interpreting `Memory`.
2. **Allocate new storage** through an ordinary allocation export in the new DLL. Give it the candidate block, the arena or array identity, and the required element count. Let the DLL choose an aligned range from the owning sub-arena and return the new offset and capacity. Follow [Step 06](06-dll-migration-tutorial.md#1.%20Give%20the%20host%20and%20DLL%20a%20small%2C%20stable%20API) for fallible exports: return `bool`, write inline `Error.message` on `false`, and don't install a destination reference on failure. For the test, allocating exactly the live count is enough. The host must check that the returned range fits and is large enough before it writes into it.
3. **Copy the live elements**, not the unused capacity. For matching scalar types and strides, copy `count * stride` bytes; the value and order remain the same. If there are zero live elements, no byte copy is needed; you can keep the candidate's normal empty representation.
4. **Install the new reference** in the candidate's array field only after that allocation and copy succeed. If anything fails, discard the candidate block. The old block and its reference remain unchanged.

The DLLs know how to resolve and allocate arrays in their own state arenas. These are separate from the host's two metadata snapshot arenas. **The host performs the migration**, just as it does for scalars. If it needs a source lookup export, call that before unloading the source; an arena-owned layout keeps the metadata alive, not the callable code. For this first version, give every array a single owner and don't preserve aliases or interior references. Two fields pointing to the same allocation need a remapping policy before you can promise to preserve that relationship.

## 3. Keep string-specific behavior separate

Both arrays and strings follow the same outline: validate the old range, allocate in the candidate, copy live data, and install a new reference. A string can still use the backward-growing string arena while other arrays use ordinary sub-arenas. Keep a separate string kind in the metadata so the migration counts the live bytes correctly and reserves room for a terminator when needed. A generic `u8` array does **not** automatically get a trailing zero.

## 4. Only then try arrays of structs

For `Enemy[]`, the old and new **element strides can differ** if `Enemy` gains or reorders fields. Use the source stride to find source element `i` and the destination stride to find destination element `i`, and apply the element's own field-copy plan to each pair. Initialize new elements or fields before copying so their defaults survive. Don't use one raw `memcpy` across changed struct layouts.

**Move on when** the `ArrayMigration` cases copy the live values, preserve the extra slot, and reject a bad count. That does not yet prove sub-arena ownership or installation of a destination reference.

**Next test:** Replace the pre-reserved destination slice with an allocation from the destination's arena. Assert that the destination reference is installed only after a successful copy; keep the same live values and default checks. Add a rejection case with too little destination arena space and confirm the source is still readable. Only after those tests pass should you add array syntax to your `.mem` language.
