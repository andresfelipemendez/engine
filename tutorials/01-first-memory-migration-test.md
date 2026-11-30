# 01 · First memory migration test: add `ammo` to `Player`

> [!info] What you'll accomplish
> 📦 **Build** two differently ordered player fixtures.
>
> ➡️ **Copy** only `hp` and reject a copy that crosses a block boundary.

Start once the [00b · Initialization tests](00b-google-test-tutorial.md) pass. Use the same `memorymigration/memorymigration.slnx` and **Debug | x64**. No DLLs, generated headers, or console app are needed.

**Where this fits in migration.** Initialization gives the destination its own defaults; migration should preserve those defaults unless a source field replaces them. Start with one observable result: move **37 HP** to the destination while leaving its **12 ammo** and the source untouched. This lesson supplies the executor for one known `CopyOp`. Step 01a will decide which operation to give it.

## 1. Add the byte-copy helper to `memory.lib`

In `memorymigration/memory/memory.h`, add this type and declaration inside the existing C linkage guards:

```c file:memorymigration/memory/memory.h
// ... (inside the C linkage guards, after memory_init)

typedef struct {
    size_t src_offset;
    size_t dest_offset;
    size_t size;
} CopyOp;

bool copy_field(const MemoryBlock *source, const MemoryBlock *destination, CopyOp op);

// ... (keep the closing C linkage and header guards)
```

## 2. Add and run the unit test

Append this test to the `memory_tests` project's `test.cpp` (`memorymigration/memory_test/test.cpp` in the checkout). The test fixture knows both layouts; the C function only sees byte ranges. `offsetof` measures each layout independently.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing MemoryInit tests)

typedef struct { int hp; } PlayerV1;
typedef struct { int hp; int ammo; } PlayerV2;

TEST(ScalarMigration, CopiesHpAndKeepsAmmoDefault)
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
> Add a stub definition beside `memory_init` in `memorymigration/memory/memory.c`. Use the declared signature, put `(void)source; (void)destination; (void)op;` in the body, and return `false`. Build `memory_tests` and run the new case: `ASSERT_TRUE(copy_field(...))` fails. If it does not link, check the C linkage guards and the project reference first.

> [!success] Green
> Replace that stub with the following. This version is only for the known-good fixture; the next test adds range checking.

In `memorymigration/memory/memory.c`, add `#include <string.h>` beside the existing include and replace the `copy_field` stub below `memory_init`. The caller supplies valid descriptors for distinct, non-overlapping buffers. `const MemoryBlock *` prevents changing either descriptor, but `destination->base` still points to writable bytes.

[`memcpy`](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/memcpy-wmemcpy) copies a specified number of bytes from a source address to a destination address. It doesn't know what `Player` is or how large either buffer is. Here, we want to copy only the bytes of `hp`, from its offset in the source layout to its independently measured offset in the destination layout. Copying the whole struct could overwrite `ammo` or put `hp` in the wrong slot. This exercise uses the same `int` representation on both sides; `memcpy` does not convert types.

```c file:memorymigration/memory/memory.c
// ... (your existing memory_init; replace the copy_field stub below)

bool copy_field(const MemoryBlock *source, const MemoryBlock *destination, CopyOp op)
{
    /* Copy only the selected field, leaving other bytes unchanged. */
    memcpy(destination->base + op.dest_offset, source->base + op.src_offset, op.size);
    return true;
}
```

Rebuild and run `ScalarMigration.CopiesHpAndKeepsAmmoDefault`. Expect one pass.

## 3. Check that the copy follows the field

Before you change the fixture, predict what lives at destination byte zero once `ammo` comes first. Then change only `PlayerV2` to `typedef struct { int ammo; int hp; } PlayerV2;`, rebuild, and rerun. The case should still pass: the copy follows the new `offsetof(PlayerV2, hp)`. A whole-object copy would instead overwrite `ammo` and leave `hp` at zero. Restore the original `PlayerV2` member order before the sentinel test below so a stray write at offset zero hits the sentinel's `hp`.

Append a separate case to the same `test.cpp`. Start the write at the end of the destination: the offset itself isn't past the limit, but no bytes remain. This exercises the fourth check independently.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing ScalarMigration.CopiesHpAndKeepsAmmoDefault test)

TEST(ScalarMigration, RejectsCopyPastDestination)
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
> Run the rejection case. The advertised block ends before the sentinel, but the underlying allocation includes it, so the unchecked version writes into that second object without writing past the actual allocation. The result and the sentinel checks fail.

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

Rebuild `memory_tests` and run the `ScalarMigration` group. Expect two passes. If the rejection test fails, check that the destination length comparison uses `destination->capacity - op.dest_offset`, not the full destination capacity.

Move on when the copy still follows `hp` after the reorder and the rejection test leaves the sentinel unchanged. The executor can check ranges, but it still can't tell whether an in-range offset belongs to `hp`. [01a · Build a copy plan from two layout tables](01a-copy-plan-tutorial.md) supplies that missing decision.
