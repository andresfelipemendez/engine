# 06 · First memory migration test: add `ammo` to `Player`

> [!info] What you'll accomplish
> 📦 **Build** two differently ordered player fixtures.
>
> ➡️ **Copy** only `hp` and reject a copy that crosses a block boundary.

**Prerequisites.** Finish [05 · Test `memory_init`](05-memory-init-tutorial.md): `out\memory_test.exe --filter=MemoryInit.*` (POSIX: `out/memory_test '--filter=MemoryInit.*'`) passes 3 tests. Run every command from the repository root. No DLLs, generated headers, or new source files are needed: this lesson adds to `memory.h`, `memory.c`, and `memory_test.c`, which the builder already compiles. Keep `devenv` running if you like; it rebuilds and reruns the tests on every save.

**Where this fits in migration.** Initialization gives the destination its own defaults; migration should preserve those defaults unless a source field replaces them. Start with one observable result: move **37 HP** to the destination while leaving its **12 ammo** and the source untouched. This lesson supplies the executor for one known `CopyOp`. Lesson 07 will decide which operation to give it.

> [!tip] Porting from the Google Test version
> If you finished this lesson under Google Test, your `test.cpp` has `PlayerV1`, `PlayerV2`, `ScalarMigration.CopierHpAndKeepsAmmoDefault`, and `ScalarMigration.RejectsCopyPastDestination`, and your `memory.c` already has `copy_field`.
>
> 1. **Cut** the two typedefs and both tests from `test.cpp` and paste them into `memory_test.c`, after the `MemoryInit` tests. `TEST` becomes `UTEST`; fix the name `CopierHpAndKeepsAmmoDefault` → `CopiesHpAndKeepsAmmoDefault`. The fixtures stay on the stack (see §2), so no arena lines are needed.
> 2. **Restore `PlayerV2`'s member order** to `{ int hp; int ammo; }`. Yours is still `{ ammo, hp }`, left over from the reorder check in §3. With that order, `RejectsCopyPastDestination` can't see a stray write: the write lands at byte 8, which is `storage[1].ammo`, and the sentinel is `storage[1].hp` at byte 12. Only the return-value check would fail.
> 3. Optionally switch the positional initializers (`{ 37 }`, `{ (unsigned char*)&prev, sizeof(prev) }`) to the designated ones below. C99 accepts both; named members survive a reorder.
> 4. Your `copy_field` puts all four checks in one `if` without braces. It's correct; splitting it into the four `if` statements of §3 makes each check line up with one row of the table there.
> 5. Run `out\memory_test.exe --filter=ScalarMigration.*`. Expect `[  PASSED  ] 2 tests.`
>
> Both pass on their first run. Mutation check: delete the four range checks from `copy_field` and rerun. `RejectsCopyPastDestination` fails at the result and at the sentinel (clang: `Actual : -1 vs 37`). If only the result fails, your `PlayerV2` order is still `{ ammo, hp }`. Restore the checks.

## 1. Add the byte-copy helper to the memory library

In `memorymigration/memory/memory.h`, add this type and declaration after `memory_init`:

```c file:memorymigration/memory/memory.h
// ... (your existing MemoryBlock, Memory, and memory_init)

typedef struct {
    size_t src_offset;
    size_t dest_offset;
    size_t size;
} CopyOp;

bool copy_field(const MemoryBlock *source, const MemoryBlock *destination, CopyOp op);

#endif
```

## 2. Add and run the unit test

Append this test to `memorymigration/memory_test/memory_test.c`. The test fixture knows both layouts; the C function only sees byte ranges. `offsetof` measures each layout independently.

These two structs stay on the stack instead of coming from the test arena. They're plain values whose layout is the subject of the test, and the test never needs more bytes than the struct itself. Lesson 03's rule is about memory a test *allocates*; there's nothing to allocate here.

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing MemoryInit tests)

typedef struct {
    int hp;
} PlayerV1;
typedef struct {
    int hp;
    int ammo;
} PlayerV2;

UTEST(ScalarMigration, CopiesHpAndKeepsAmmoDefault)
{
    PlayerV1 source_player = {.hp = 37};
    /* A distinct default makes an accidental write into ammo visible. */
    PlayerV2 destination_player = {.ammo = 12};
    const CopyOp copy_hp = {
        .src_offset = offsetof(PlayerV1, hp),
        .dest_offset = offsetof(PlayerV2, hp),
        .size = sizeof(source_player.hp),
    };

    const MemoryBlock source = {
        .base = (unsigned char *)&source_player,
        .capacity = sizeof(source_player),
    };
    const MemoryBlock destination = {
        .base = (unsigned char *)&destination_player,
        .capacity = sizeof(destination_player),
    };

    ASSERT_TRUE(copy_field(&source, &destination, copy_hp));
    EXPECT_EQ(37, source_player.hp);
    EXPECT_EQ(37, destination_player.hp);
    EXPECT_EQ(12, destination_player.ammo);
}
```

> [!failure] Red
> Add a stub definition after `memory_init` in `memorymigration/memory/memory.c`. Use the declared signature, put `(void)source; (void)destination; (void)op;` in the body, and return `false`. Save (or run `build.exe`; POSIX: `./build`): `ASSERT_TRUE(copy_field(...))` fails with `Expected : true` / `Actual : false`. If the linker reports `copy_field` as unresolved instead, compare the stub's name and parameter types with the declaration.

> [!success] Green
> Replace that stub with the following. This version is only for the known-good fixture; the next test adds range checking.

In `memorymigration/memory/memory.c`, add `#include <string.h>` after `#include "memory.h"` and replace the `copy_field` stub below `memory_init`. Lesson 01 renamed the repository's root `string.h` to `engine_string.h`, so this include reaches the C library. The caller supplies valid descriptors for distinct, non-overlapping buffers. `const MemoryBlock *` prevents changing either descriptor, but `destination->base` still points to writable bytes.

[`memcpy`](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/memcpy-wmemcpy) copies a specified number of bytes from a source address to a destination address ([C99 §7.21.2.1](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). It doesn't know what `Player` is or how large either buffer is. Here, we want to copy only the bytes of `hp`, from its offset in the source layout to its independently measured offset in the destination layout. Copying the whole struct could overwrite `ammo` or put `hp` in the wrong slot. This exercise uses the same `int` representation on both sides; `memcpy` does not convert types.

```c file:memorymigration/memory/memory.c
// ... (your existing memory_init; replace the copy_field stub below)

bool copy_field(const MemoryBlock *source, const MemoryBlock *destination, CopyOp op)
{
    /* Copy only the selected field, leaving other bytes unchanged. */
    memcpy(destination->base + op.dest_offset, source->base + op.src_offset, op.size);
    return true;
}
```

Rerun, or run only this set: `out\memory_test.exe --filter=ScalarMigration.*` (POSIX: `out/memory_test '--filter=ScalarMigration.*'`). Expect one pass.

## 3. Check that the copy follows the field

Before you change the fixture, predict what lives at destination byte zero once `ammo` comes first. Then change only `PlayerV2` so `int ammo;` comes before `int hp;`, save, and rerun. The case should still pass: the copy follows the new `offsetof(PlayerV2, hp)`. A whole-object copy would instead overwrite `ammo` and leave `hp` at zero. Restore the original `PlayerV2` member order before the sentinel test below so a stray write at offset zero hits the sentinel's `hp`.

Append a separate case to `memory_test.c`. Start the write at the end of the destination: the offset itself isn't past the limit, but no bytes remain. This exercises the fourth check independently.

```c file:memorymigration/memory_test/memory_test.c
// ... (your existing ScalarMigration.CopiesHpAndKeepsAmmoDefault test)

UTEST(ScalarMigration, RejectsCopyPastDestination)
{
    PlayerV1 source_player = {.hp = 37};
    PlayerV2 storage[2] = {0};
    storage[0].ammo = 12;
    storage[1].hp = -1;
    const MemoryBlock source = {
        .base = (unsigned char *)&source_player,
        .capacity = sizeof(source_player),
    };
    /* Expose only the first player; the second catches a stray write. */
    const MemoryBlock destination = {
        .base = (unsigned char *)&storage,
        .capacity = sizeof(storage[0]),
    };
    const CopyOp op = {
        .src_offset = offsetof(PlayerV1, hp),
        .dest_offset = destination.capacity,
        .size = sizeof(source_player.hp),
    };

    EXPECT_FALSE(copy_field(&source, &destination, op));
    EXPECT_EQ(0, storage[0].hp);
    EXPECT_EQ(12, storage[0].ammo);
    EXPECT_EQ(-1, storage[1].hp);
}
```

> [!failure] Red
> Run the rejection case. The advertised block ends before the sentinel, but the underlying array includes it, so the unchecked version writes into that second object without writing past the actual storage. The result and the sentinel checks fail:
>
> ```text
> [ RUN      ] ScalarMigration.RejectsCopyPastDestination
> memorymigration/memory_test/memory_test.c:99: Failure
>   Expected : false
>     Actual : true
> memorymigration/memory_test/memory_test.c:102: Failure
>   Expected : (-1) == (storage[1].hp)
>     Actual : -1 vs 37
> ```
>
> That's clang's output. Under MSVC the sentinel failure prints only `Failure (Expected == Actual)` ([Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)).

> [!success] Green
> Insert this guard immediately before `memcpy` in `copy_field`:

```c file:memorymigration/memory/memory.c
bool copy_field(const MemoryBlock *source, const MemoryBlock *destination, CopyOp op)
{
    /* First prove that both starts are at or before the end of their blocks. */
    if (op.src_offset > source->capacity) {
        return false;
    }
    if (op.dest_offset > destination->capacity) {
        return false;
    }

    const size_t source_bytes_remaining = source->capacity - op.src_offset;
    const size_t destination_bytes_remaining = destination->capacity - op.dest_offset;
    if (op.size > source_bytes_remaining) {
        return false;
    }
    if (op.size > destination_bytes_remaining) {
        return false;
    }

    // ... (keep the memcpy and success return)
}
```

Read the four conditions as two questions per block:

| Check | Why it matters |
| --- | --- |
| `op.src_offset > source->capacity` | The read can't start past the source block. |
| `op.dest_offset > destination->capacity` | The write can't start past the destination block. |
| `op.size > source_bytes_remaining` | Even a valid start may leave too few bytes to read. |
| `op.size > destination_bytes_remaining` | Even a valid start may leave too few bytes to write. |

For example, offset **6** in an **8-byte** block leaves `8 - 6 = 2` bytes: byte 6 and byte 7. A two-byte copy fits exactly; a four-byte copy would go past byte 7. Offset **9** is a different failure: it isn't a valid start, so return before subtracting. `size_t` is unsigned, so `8 - 9` would wrap to a large number, not a negative one ([WG14 C99 draft, §6.2.5](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)).

![In an eight-byte block, only bytes 6 and 7 remain at offset 6. Byte 8 is outside the block.](diagrams/copy-range.svg)

Use the right edge of the grid to predict `RejectsCopyPastDestination`: if the start is exactly the capacity, the start check accepts it, but zero bytes remain. Which assertion detects a copy that ignored that second check? The sentinel in `storage[1]` must stay `-1`.

Rerun the `ScalarMigration` set. Expect `[  PASSED  ] 2 tests.`, and the full `build` run still passes. If the rejection test fails, check that the destination length comparison uses `destination->capacity - op.dest_offset`, not the full destination capacity.

## What you proved

- `copy_field` moves exactly the bytes of one field between two independently measured layouts, and the copy follows `hp` when the destination reorders its members.
- A copy that starts at the end of the destination is refused before any byte moves, and the sentinel shows nothing was written.

What you haven't proved: the executor can check ranges, but it still can't tell whether an in-range offset belongs to `hp`. Move on when the copy still follows `hp` after the reorder and the rejection test leaves the sentinel unchanged. **Next:** [07 · Build a copy plan from two layout tables](07-copy-plan-tutorial.md) supplies that missing decision.
