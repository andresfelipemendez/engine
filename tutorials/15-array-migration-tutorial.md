# 15 · Migrate arrays between memory blocks

> [!info] What you'll accomplish
> ➡️ **Copy** the live elements of an inline or arena-backed array.
>
> 🛡️ **Preserve** destination defaults and reject counts that exceed the reserved range.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [04](04-test-watch-tutorial.md): `build.exe` (Windows) or `./build` (POSIX) compiles and runs the C99 test program. From [Lesson 06](06-first-memory-migration-test.md) you need `MemoryBlock`, `CopyOp`, and `copy_field` in `memorymigration/memory/memory.h` and `memory.c`, with the memory tests in `memorymigration/memory_test/memory_test.c`. For the second fixture, revisit [sub-arenas](11-sub-arena-tutorial.md). You can run both fixtures without generated schemas or DLLs; the final sections show how they relate to [Lesson 14](14-dll-migration-tutorial.md). Run every command from the repository root: on Windows in the x64 Native Tools Command Prompt, on POSIX in any terminal with `cc`.

**Where this fits in migration.** Lesson 14 moved one scalar and left the candidate's defaults intact. An **inline array** adds a count: copy the shared elements, not the whole destination. An **arena-backed array** adds an indirection: the field stores a reference to elements elsewhere in the block, so copying the reference would point at the wrong destination bytes. Prove each case in a unit test before attempting DLL integration. Start with `i32` elements; strings add a terminator rule that would obscure the first checkpoint.

This lesson adds no new files. The tests go in `memory_test.c` and `copy_scores` goes in `memory.c`, both already in `TEST_SOURCES` in `memorymigration/memory/builder.c`, so you don't rerun the bootstrap script. Every fixture is a plain struct or array on the stack, small and fully initialized, so these tests don't take memory from `test_arena_reset()`.

> [!note] Porting from the Google Test version
> Skip this box if you haven't done this lesson before. Your current `test.cpp` has no `ArrayMigration` tests and `memory.c` has no `copy_scores`, so you're starting fresh.
>
> If you finished it under Google Test, you have four `ArrayMigration` tests in `memorymigration/memory_test/test.cpp`: `PreservesDefaultInNewSlot`, `CopiesLiveScoresToADifferentOffset`, `RejectsTooFewDestinationSlots`, and `RejectsACountWhoseByteSizeWraps`, plus `GameV1` and `GameV2`.
>
> 1. Move them, with `GameV1` and `GameV2`, to the end of `memorymigration/memory_test/memory_test.c`. Make sure the file includes `<stddef.h>` (for `offsetof`) and `<stdint.h>`.
> 2. Change `TEST(ArrayMigration, Name)` to `UTEST(ArrayMigration, Name)`. The `ASSERT_*` and `EXPECT_*` names and argument order stay the same.
> 3. The fixtures are stack arrays with no `malloc`, so they stay as they are.
> 4. In `memory.h`, `ArrayRef` and `copy_scores` stay. If the `#ifdef __cplusplus` / `extern "C"` blocks are still there, delete them. Tests are C now.
> 5. Run `build.exe`, then `out\memory_test.exe --filter=ArrayMigration.*` (POSIX: `out/memory_test '--filter=ArrayMigration.*'`). Expect `[  PASSED  ] 4 tests.`

## 1. Inline arrays: copy elements, not the whole struct

Append the following to `memorymigration/memory_test/memory_test.c`, after the scalar migration tests from [Lesson 06](06-first-memory-migration-test.md). For the first run set `.size = 0` in the fixture's `CopyOp`: it describes the right locations but no bytes. If the file doesn't already include `<stddef.h>` and `<stdint.h>`, add them below `#include "memory.h"`: `offsetof` comes from the first and `int32_t` from the second. Reuse `copy_field` from `memory.c`. Leave `.mem` and the DLLs alone for this checkpoint.

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing scalar migration and copy-plan tests)

typedef struct { int32_t scores[2]; } GameV1;
typedef struct { int32_t scores[3]; } GameV2;

UTEST(ArrayMigration, PreservesDefaultInNewSlot)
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
> With the zero-byte operation, run `build.exe` (POSIX: `./build`). `ArrayMigration.PreservesDefaultInNewSlot` fails twice: the destination scores stay at `-1`.

Under clang the first failure reads as below (your line number depends on what `memory_test.c` already holds). MSVC prints only the file, the line, and `Failure (Expected == Actual)`, without the values ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)).

```text
memorymigration/memory_test/memory_test.c:43: Failure
  Expected : (10) == (destination_game.scores[0])
    Actual : 10 vs -1
```

> [!success] Green
> Use `.size = sizeof(source_game.scores)` as shown and run `build.exe` again. The first two scores change, and the extra slot still has its default. No element loop is needed for contiguous values with identical representations.

Before trying the next variation, predict whether a copy sized for the three-element destination reads outside the two-element source. Temporarily use `sizeof(destination_game.scores)` as the byte count and change the copy assertion to `EXPECT_FALSE`. Change the expectations for the first two destination slots to `-1` too, so all three keep their original value: nothing should be written on rejection. Run `out\memory_test.exe --filter=ArrayMigration.*` (POSIX: `out/memory_test '--filter=ArrayMigration.*'`; quote it, or zsh stops with `no matches found`). It passes: `copy_field` refuses 12 bytes from an 8-byte source. Restore the original byte count and success assertions. Kind validation belongs in the later metadata-driven copy planner, not this byte-copy helper.

**Common failure:** `use of undeclared identifier 'offsetof'` (MSVC `C3861`) or `unknown type name 'int32_t'` means `memory_test.c` is missing `<stddef.h>` or `<stdint.h>`.

## 2. Arena-backed arrays: move the contents and rebuild the reference

Once inline arrays work, add the following type to `memorymigration/memory/memory.h` next to `CopyOp`, and add `<stdint.h>` with the header's includes. Start with two already-reserved ranges; allocating those ranges is a separate job. A persistent reference stores an offset, not a C pointer. Put it in a shared DLL header later only if the modules need to exchange it directly.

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

Add this declaration after `copy_field` in `memory.h`. In `memorymigration/memory/memory.c`, add a matching definition below `copy_field`. For the first run its body casts the four arguments to `void` and returns `false`. The header's `<stdint.h>` also supplies `int32_t` and `SIZE_MAX` to the source.

```c file:memorymigration/memory/memory.h
// ... (your existing copy_field declaration)

bool copy_scores(const MemoryBlock *source, const MemoryBlock *destination,
                 ArrayRef source_ref, ArrayRef destination_ref);

// ... (keep the other declarations and the closing #endif)
```

Append to `memorymigration/memory_test/memory_test.c`. The fixture stands in for two blocks with pre-reserved slices. The destination reference is chosen independently; it must not be overwritten with the source offset.

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing ArrayMigration.PreservesDefaultInNewSlot test)

UTEST(ArrayMigration, CopiesLiveScoresToADifferentOffset)
{
    int32_t source_words[] = {0, 10, 20, 99, 0, 0};
    int32_t destination_words[] = {0, 0, 0, -1, -1, -1};
    const MemoryBlock source = {
        .base = (unsigned char *)&source_words,
        .capacity = sizeof(source_words),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_words,
        .capacity = sizeof(destination_words),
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
> Run `build.exe`. `ArrayMigration.CopiesLiveScoresToADifferentOffset` fails at `ASSERT_TRUE` (clang: `Expected : true`, `Actual : false`): the stub returns `false` before touching either block.

> [!success] Green
> Replace the stub below `copy_field` with the known-small-offset version below. Run `build.exe` again, or `out\memory_test.exe --filter=ArrayMigration.*` after it builds: the new test should see `10, 20, -1` in destination slots 3–5.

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
> Run `build.exe`. `EXPECT_FALSE` in `ArrayMigration.CopiesLiveScoresToADifferentOffset` fails (clang: `Expected : false`, `Actual : true`): `copy_field` checked the block bounds, not the source reservation.

> [!success] Green
> Insert the following check **after** `bytes_per_score` and **before** the live-count comment, cast, and multiplication. The source must contain its own live count. Run `build.exe`: the `ArrayMigration` group shows two passes. If the bad count still succeeds, make sure the check runs **before** `copy_field`.

```c file:memorymigration/memory/memory.c
bool copy_scores(const MemoryBlock *source, const MemoryBlock *destination,
                 ArrayRef source_ref, ArrayRef destination_ref)
{
    // ... (keep const size_t bytes_per_score = sizeof(int32_t);)

    if (source_ref.count > source_ref.capacity) {
        return false;
    }

    // ... (keep the cast, bytes_to_copy multiplication, CopyOp initializer, and return)
}
```

### Reject a destination with too few slots

The destination needs its own check. Before running the next test, predict why it should fail even though the destination block still has room. Append:

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing ArrayMigration.CopiesLiveScoresToADifferentOffset test)

UTEST(ArrayMigration, RejectsTooFewDestinationSlots)
{
    int32_t source_words[] = {0, 10, 20, 99, 0, 0};
    int32_t destination_words[] = {0, 0, 0, -1, -1, -1};
    const MemoryBlock source = {
        .base = (unsigned char *)&source_words,
        .capacity = sizeof(source_words),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_words,
        .capacity = sizeof(destination_words),
    };
    const ArrayRef source_ref = {.offset = sizeof(int32_t), .count = 2, .capacity = 3};
    /* The block has room after byte 12, but the reservation holds one score. */
    const ArrayRef destination_ref = {.offset = 3 * sizeof(int32_t), .count = 0, .capacity = 1};
    EXPECT_FALSE(copy_scores(&source, &destination, source_ref, destination_ref));
    EXPECT_EQ(-1, destination_words[3]);
    EXPECT_EQ(-1, destination_words[4]);
}
```

> [!failure] Red
> Run `build.exe`. `copy_scores` returns `true` and writes `10, 20` into slots 3–4, so all three assertions fail (clang: `Actual : -1 vs 10` and `Actual : -1 vs 20` for the slots). Slot 4 belongs to whatever follows the one-slot reservation; the test array still owns it, so the overrun is visible and safe.

> [!success] Green
> Insert this check directly after the source check. Run `build.exe`: the `ArrayMigration` group shows three passes.

```c file:memorymigration/memory/memory.c
    // ... (keep the source count check)

    if (source_ref.count > destination_ref.capacity) {
        return false;
    }
```

### Reject a count whose byte size wraps

`count * bytes_per_score` is a `size_t` multiplication, which wraps instead of failing ([C99 §6.2.5 ¶9](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). With a 64-bit `size_t` (x64 Windows, and 64-bit macOS and Linux), `SIZE_MAX / 4 + 1` scores is `2^62`; times four bytes is `2^64`, which wraps to `0`. A zero-byte `copy_field` succeeds, so a nonsense count would report success. Append:

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing ArrayMigration.RejectsTooFewDestinationSlots test)

UTEST(ArrayMigration, RejectsACountWhoseByteSizeWraps)
{
    int32_t source_words[] = {10, 20};
    int32_t destination_words[] = {-1, -1};
    const MemoryBlock source = {
        .base = (unsigned char *)&source_words,
        .capacity = sizeof(source_words),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_words,
        .capacity = sizeof(destination_words),
    };
    /* Both capacities agree, so only the multiplication can catch this. */
    const uint64_t too_many = (uint64_t)(SIZE_MAX / sizeof(int32_t)) + 1;
    const ArrayRef source_ref = {.offset = 0, .count = too_many, .capacity = too_many};
    const ArrayRef destination_ref = {.offset = 0, .count = 0, .capacity = too_many};
    EXPECT_FALSE(copy_scores(&source, &destination, source_ref, destination_ref));
}
```

> [!failure] Red
> Run `build.exe`. `bytes_to_copy` wraps to `0`, `copy_field` copies nothing, and `copy_scores` returns `true`, so `EXPECT_FALSE` fails.

> [!success] Green
> Insert the overflow check after the two capacity checks. Dividing first means the comparison can't overflow. Run `build.exe`, then `out\memory_test.exe --filter=ArrayMigration.*`: expect `[  PASSED  ] 4 tests.`

```c file:memorymigration/memory/memory.c
    // ... (keep the source and destination capacity checks)

    const size_t max_scores_with_representable_byte_count = SIZE_MAX / bytes_per_score;
    if (source_ref.count > max_scores_with_representable_byte_count) {
        return false;
    }

    // ... (keep the cast, bytes_to_copy multiplication, CopyOp initializer, and return)
```

**Common failure:** if `RejectsACountWhoseByteSizeWraps` still fails, check that the new `if` compares `source_ref.count`, the element count, and not `bytes_to_copy`. The byte count has already wrapped to `0`, which is far below any limit.

**Later, for a 32-bit target only.** `ArrayRef` stores 64-bit offsets, but `size_t` is 32 bits on x86, so `(size_t)source_ref.offset` can silently drop the high bits there. When you add a 32-bit build, add a test with `.offset = (uint64_t)SIZE_MAX + 1` and then this guard before the cast:

```c file:memorymigration/memory/memory.c
    if (source_ref.offset > SIZE_MAX || destination_ref.offset > SIZE_MAX) {
        return false;
    }
```

Don't add it to the 64-bit build yet. A 64-bit `size_t` can hold every `uint64_t`, so no 64-bit test can fail without it: deleting the guard there changes nothing.

This checkpoint validates the live copy, not ownership of either reserved range or installation of a destination reference.

For the prototype, use `{0}` as the canonical empty reference, since byte zero is occupied by `Memory`. A reserved array can also have `count == 0` and a nonzero offset and capacity. The declared field metadata says **this field stores an `ArrayRef`**, and describes the element kind, stride, and required alignment. The `ArrayRef` in a live block supplies the current offset, count, and capacity. Neither the reference nor the metadata is enough on its own.

![The test copies scores 10 and 20 from source offset 4 to destination offset 12. It skips source value 99, and the third destination slot stays −1.](diagrams/array-migration.svg)

Trace the brackets before rerunning `ArrayMigration.CopiesLiveScoresToADifferentOffset`: if you copied three scores instead of two, which destination assertion would fail? The third slot at byte `20` (`0x14`) would get `99` instead of `-1`. The test copies eight bytes; it does not yet install the destination reference. A full migration can change both **offset** and **capacity**. Copying the source `ArrayRef` as an ordinary field would incorrectly point to byte `4` in the destination instead of byte `12`.

### How the host and DLL cooperate

1. **Read the source reference** using the field offset and shared reference format. If reading generic block bytes, `memcpy` the validated reference bytes into a local `ArrayRef` rather than casting an arbitrary byte address. Check `count <= capacity`. For a nonempty allocation, check the offset, alignment, and that `capacity <= bytes_remaining / stride` before multiplying; also verify the backing range belongs to the owning sub-arena, not just somewhere in the block. The V1 DLL can expose an ordinary array lookup operation to validate that ownership without the host interpreting `Memory`.
2. **Allocate destination storage** through an ordinary allocation export in the V2 DLL. Give it the candidate block, the arena or array identity, and the required element count. Let the DLL choose an aligned range from the owning sub-arena and return the destination offset and capacity. Follow [Lesson 14 §1](14-dll-migration-tutorial.md#1.%20Give%20the%20host%20and%20DLL%20a%20small%2C%20stable%20API) for fallible exports: return `bool`, write inline `Error.message` on `false`, and don't install a destination reference on failure. For the test, allocating exactly the live count is enough. The host must check that the returned range fits and is large enough before it writes into it.
3. **Copy the live elements**, not the unused capacity. For matching scalar types and strides, copy `count * stride` bytes; the value and order remain the same. If there are zero live elements, no byte copy is needed; you can keep the candidate's normal empty representation.
4. **Install the destination reference** in the candidate's array field only after that allocation and copy succeed. If anything fails, discard the candidate block. The source block and its reference remain unchanged.

The DLLs know how to resolve and allocate arrays in their own state arenas. These are separate from the host's two metadata snapshot arenas. **The host performs the migration**, just as it does for scalars. If it needs a source lookup export, call that before unloading the source; an arena-owned layout keeps the metadata alive, not the callable code. For this first version, give every array a single owner and don't preserve aliases or interior references. Two fields pointing to the same allocation need a remapping policy before you can promise to preserve that relationship.

## 3. Keep string-specific behavior separate

Both arrays and strings follow the same outline: validate the source range, allocate in the candidate, copy live data, and install a destination reference. A string can still use the backward-growing string arena while other arrays use ordinary sub-arenas. Keep a separate string kind in the metadata so the migration counts the live bytes correctly and reserves room for a terminator when needed. A generic `u8` array does **not** automatically get a trailing zero.

## 4. Only then try arrays of structs

For `Enemy[]`, the V1 and V2 **element strides can differ** if `Enemy` gains or reorders fields. Use the source stride to find source element `i` and the destination stride to find destination element `i`, and apply the element's own field-copy plan to each pair. Initialize new elements or fields before copying so their defaults survive. Don't use one raw `memcpy` across changed struct layouts.

## What you proved

Run `build.exe` (POSIX: `./build`), then `out\memory_test.exe --filter=ArrayMigration.*`. Expect `[  PASSED  ] 4 tests.` and exit status `0` from `build`.

- The `ArrayMigration` cases copy the live values, preserve the extra slot, and reject a bad source count, a short destination reservation, and a count whose byte size wraps.
- They don't yet prove sub-arena ownership or installation of a destination reference.

**Next test:** Replace the pre-reserved destination slice with an allocation from the destination's arena. Start that test with `Arena *arena = test_arena_reset();` and take the destination block's backing from it, as [Lesson 03 §5](03-lifetimes-tutorial.md#5.%20The%20convention%20every%20later%20lesson%20uses) describes. Assert that the destination reference is installed only after a successful copy; keep the same live values and default checks. Add a rejection case with too little destination arena space and confirm the source is still readable. Only after those tests pass should you add array syntax to your `.mem` language.

**Next lesson:** [16 · C-header AST and layout](16-ast-layout-tutorial.md) is optional. The main path continues at [17 · Builder](17-builder-tutorial.md).
