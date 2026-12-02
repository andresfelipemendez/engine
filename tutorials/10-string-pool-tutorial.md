# 10 · Store and migrate strings by offset

> [!info] What you'll accomplish
> 🧵 **Store** strings and their terminators by growing the pool down from `back`.
>
> ➡️ **Migrate** the bytes and install a destination reference.

**Prerequisites.** Finish [Lesson 08](08-memory-index-tutorial.md) first; [Lesson 09](09-live-layout-tutorial.md) is recommended but not required. `out\memory_test.exe --filter=Memory*` (POSIX: `out/memory_test '--filter=Memory*'`) passes 5 tests. Work from the repository root. Declarations go in `memorymigration/memory/memory.h` before `#endif`, code in `memory.c`, tests in `memorymigration/memory_test/memory_test.c`. The builder already compiles all three, so this lesson adds no files to its lists. These are proposed edits, not APIs already provided by the library.

**Where this fits in migration.** A scalar's bytes can be copied directly; a string reference points to bytes stored elsewhere in its block. Even an in-range source offset may name the wrong bytes in the destination. This optional lesson establishes the pattern used again for arena-backed arrays in [Lesson 15](15-array-migration-tutorial.md): move the bytes, then install a destination reference.

In this exercise, `front` continues to mark the end of the upward-growing regions. `back` becomes the start of the occupied string pool: adding a string moves it toward `front`. The host still owns the block. `StringRef` is a pair of byte counts (`offset` from the block base, `length` excluding the terminating zero), not a pointer.

Every test that needs a block takes it from the shared test arena (Lesson 03 §5): `Arena *arena = test_arena_reset();` first, then `arena_alloc`. A fresh block reads `0xCD` everywhere until `memory_init` writes it, so a test that reads a byte nobody wrote sees `0xCD` in every run order.

> [!tip] Porting from the Google Test version
> Your `test.cpp` has no `StringPool` tests (only `memory.h`'s `StringRef` type exists), so there's nothing to port: start at §1. If you did this lesson elsewhere under Google Test, the port is mechanical. `TEST` becomes `UTEST`; `{}` becomes `{0}`; `ASSERT_NE(nullptr, x)` becomes `ASSERT_TRUE(x != NULL)` and `EXPECT_EQ(nullptr, x)` becomes `EXPECT_TRUE(x == NULL)`; a braced argument such as `{.offset = 256, .length = 0}` becomes a named `const StringRef probe = {...};`. Every `malloc`/`free` pair becomes `test_arena_reset` plus `arena_alloc`. The `Check…` helpers can't keep their assertions, because a utest assertion only compiles inside a `UTEST` body; inline the single-use ones and turn the shared ones into the assertion-free `push_into_index` and `resolve_after_door` from §2.2 and §3.3. Then run `out\memory_test.exe --filter=StringPool.*` and expect `[  PASSED  ] 15 tests.`

## 1. Append two strings from the back

Keep the existing `StringRef` in your `memory.h`. If your header does not have it yet, add the type shown below immediately after `MemoryBlock`. Add the function declaration immediately after `memory_init`. The caller supplies readable text with at least `length` bytes; it doesn't need to supply a terminating zero. This helper operates on an initialized block.

```c file:memorymigration/memory/memory.h
/* ... existing MemoryBlock ... */
typedef struct {
    size_t offset;
    size_t length;
} StringRef;

/* ... keep the existing index declarations ... */
bool memory_init(MemoryBlock block);
bool memory_push_string(MemoryBlock block, const char *text, size_t length,
                        StringRef *result);
/* ... keep the existing copy and planner declarations ... */
```

Add this compiling stub between `memory_init` and `copy_field` in `memory.c`:

```c file:memorymigration/memory/memory.c
/* ... existing memory_init ... */
bool memory_push_string(MemoryBlock block, const char *text, size_t length,
                        StringRef *result)
{
    (void)block;
    (void)text;
    (void)length;
    (void)result;
    return false;
}
/* ... existing copy_field ... */
```

Append a case to `memory_test.c`, and add `#include <string.h>` with its other includes if it isn't there: the test uses `memcmp`. The test asserts that `memory_init` succeeded before it reads the index, so a failed init stops the test instead of reading poison.

```c file:memorymigration/memory_test/memory_test.c
// ... existing tests ...

UTEST(StringPool, AppendsFromBack)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    Memory *index = (Memory *)block.base;
    const size_t original_front = index->front;
    StringRef door = {0};
    StringRef open = {0};
    ASSERT_TRUE(memory_push_string(block, "door", 4, &door));
    ASSERT_TRUE(memory_push_string(block, "open", 4, &open));
    EXPECT_EQ(251u, door.offset);
    EXPECT_EQ(246u, open.offset);
    EXPECT_EQ(4u, open.length);
    EXPECT_EQ(0, memcmp(block.base + 251, "door", 5));
    EXPECT_EQ(0, memcmp(block.base + 246, "open", 5));
    EXPECT_EQ(246u, index->back);
    EXPECT_EQ(original_front, index->front);
}
```

> [!failure] Red
> Run `build.exe` (POSIX: `./build`). In `StringPool.AppendsFromBack`, the first `memory_push_string` returns `false` (clang: `Expected : true`, `Actual : false`; MSVC prints only the file and line, see [Lesson 00 §2](00-bootstrap-tutorial.md#2.%20Vendor%20%60utest.h%60)).

> [!success] Green
> Replace just the stub body with the code below. `memory.c` already includes `<string.h>` for `memcpy`; it also declares `memmove`. This first version trusts the index and assumes the text fits; §2 adds one guard per failure, each driven by its own test.

```c file:memorymigration/memory/memory.c
/* ... inside memory_push_string ... */
    Memory *index = (Memory *)block.base;

    /* Temporary: assumes a valid index and enough room before front (see §2). */
    const size_t stored_bytes = length + 1;
    const size_t offset = index->back - stored_bytes;
    unsigned char *slot = block.base + offset;
    memmove(slot, text, length);
    slot[length] = '\0';
    index->back = offset;
    *result = (StringRef){.offset = offset, .length = length};
    return true;
```

`256` (previous `back`) minus `5` (`4` text bytes plus `1` terminator) gives `251`. The second append uses the updated `back`, so `251 − 5 = 246`. `memmove` also permits overlapping byte ranges ([C99 draft §7.21.2.2](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). If `door.offset` is `252`, check whether you reserved space for its terminator.

![One cell per byte: door starts at 0xFB after the first append, then open starts at 0xF6. Each string occupies five cells, including its terminator.](diagrams/string-pool.svg)

Trace `back` from right to left before running `StringPool.AppendsFromBack`. The second append must move `back` to the start of `open`, not to the terminator of `door` or the start of the free gap.

## 2. Reject what doesn't fit, one guard at a time

Each test below breaks one assumption of the first version. Every fixture keeps the unchecked write inside the real allocation, so each red is an assertion failure, not a write past the end. If a fixture needs a smaller block, the test allocates more bytes from the arena than it advertises in `capacity`.

### 2.1 Leave room for the terminator

Append these two independent cases. Set `front` to `240` **only in the fixture** to simulate other reservations. One test fills the entire gap including the terminator; the other asks for the same gap without room for that terminator.

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.AppendsFromBack ...

UTEST(StringPool, FitsExactlyWithTerminator)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    Memory *index = (Memory *)block.base;
    /* Pretend other reservations already took everything below byte 240. */
    index->front = 240;
    StringRef ref = { .offset = 99, .length = 1 };
    const char text[] = "0123456789abcdef";
    /* 15 text bytes + 1 terminator = the whole 16-byte gap. */
    ASSERT_TRUE(memory_push_string(block, text, 15, &ref));
    EXPECT_EQ(240u, ref.offset);
    EXPECT_EQ(240u, index->back);
    EXPECT_EQ(0, block.base[255]);
    EXPECT_EQ(240u, index->front);
}

UTEST(StringPool, RejectsTextThatLeavesNoTerminatorSpace)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    Memory *index = (Memory *)block.base;
    index->front = 240;
    StringRef ref = { .offset = 99, .length = 1 };
    const char text[] = "0123456789abcdef";
    /* 16 text bytes + 1 terminator = one byte more than the gap. */
    EXPECT_FALSE(memory_push_string(block, text, 16, &ref));
    EXPECT_EQ(256u, index->back);
    EXPECT_EQ(99u, ref.offset);
    EXPECT_EQ(1u, ref.length);
    EXPECT_EQ(240u, index->front);
}
```

> [!failure] Red
> `RejectsTextThatLeavesNoTerminatorSpace` fails: the 17 stored bytes land at `239`–`255`, one byte past `front`, and `back` becomes `239`. Under clang:
>
> ```text
> [ RUN      ] StringPool.RejectsTextThatLeavesNoTerminatorSpace
> memorymigration/memory_test/memory_test.c:…: Failure
>   Expected : false
>     Actual : true
> memorymigration/memory_test/memory_test.c:…: Failure
>   Expected : (256u) == (index->back)
>     Actual : 256 vs 239
> ```
>
> followed by `ref.offset` (`99 vs 239`) and `ref.length` (`1 vs 16`). `FitsExactlyWithTerminator` already passes because there is no guard yet to get wrong; it pins the boundary for the guard you're about to write.

> [!success] Green
> Insert the gap check after `index` and before `stored_bytes`, then run `build.exe` and `out\memory_test.exe --filter=StringPool.*` (POSIX: `out/memory_test '--filter=StringPool.*'`): expect `[  PASSED  ] 3 tests.`

```c file:memorymigration/memory/memory.c
/* ... inside memory_push_string, after Memory *index = ... ... */
    /* Temporary: assumes front <= back (see §2.2). */
    const size_t gap = index->back - index->front;
    if (length >= gap) {
        return false; /* Need one more byte for the terminator. */
    }

    const size_t stored_bytes = length + 1;
/* ... keep the offset calculation, copy, and updates ... */
```

The gap is `256 − 240 = 16` bytes. A length of `15` uses all 16 bytes with the terminator; a length of `16` needs 17. `length < gap` proves both that `length + 1` won't overflow and that the resulting slot won't cross `front`. **Mutation check:** temporarily write `length + 1 >= gap`. `FitsExactlyWithTerminator` now fails because the check refuses a string that fits. Restore `length >= gap` and rerun.

### 2.2 Reject a corrupt index

The next four tests share one helper. It initializes 320 real bytes from the arena, then overwrites `front` and `back` or advertises a smaller `capacity`. In each fixture, the unchecked write still lands inside those 320 bytes.

The helper can't contain assertions: utest's `ASSERT_*` and `EXPECT_*` write to the running test's own `utest_result` parameter, which exists only inside a `UTEST` body. So the helper does the setup and the one call, reports what happened through its outputs, and leaves every check to the test. It returns `NULL` if the setup itself failed, so the test can stop before reading anything.

Add it after `RejectsTextThatLeavesNoTerminatorSpace`, then the first test:

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.RejectsTextThatLeavesNoTerminatorSpace ...

/* Initializes 320 real bytes, overwrites front and back, then pushes "door"
   through a block that advertises advertised_capacity bytes. No assertions:
   utest's macros work only inside a UTEST body. Returns NULL if setup failed. */
static Memory *push_into_index(Arena *arena, size_t advertised_capacity,
                               size_t front, size_t back,
                               bool *pushed, StringRef *ref)
{
    const MemoryBlock storage = { .base = arena_alloc(arena, 320, 16), .capacity = 320 };
    if (storage.base == NULL || !memory_init(storage)) {
        return NULL;
    }
    Memory *index = (Memory *)storage.base;
    index->front = front;
    index->back = back;
    /* Same bytes, possibly a smaller advertised size. */
    const MemoryBlock advertised = { .base = storage.base, .capacity = advertised_capacity };
    *pushed = memory_push_string(advertised, "door", 4, ref);
    return index;
}

UTEST(StringPool, RejectsFrontPastBack)
{
    Arena *arena = test_arena_reset();
    bool pushed = true;
    StringRef ref = { .offset = 99, .length = 1 };
    const Memory *index = push_into_index(arena, 320, 250, 240, &pushed, &ref);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(pushed);
    EXPECT_EQ(240u, index->back);
    EXPECT_EQ(99u, ref.offset);
}
```

> [!failure] Red
> `back − front` is `240 − 250`, which wraps to a huge `size_t`. `door` "fits", lands at `235`, and `back` becomes `235` (clang: `Actual : 240 vs 235`).

> [!success] Green
> Replace the temporary comment above `gap` with this check. Rerun: `StringPool.*` expects `[  PASSED  ] 4 tests.`

```c file:memorymigration/memory/memory.c
/* ... inside memory_push_string, after Memory *index = ... ... */
    /* Check the order before subtracting so size_t cannot wrap. */
    if (index->front > index->back) {
        return false;
    }
    const size_t gap = index->back - index->front;
/* ... keep the length check and the rest ... */
```

Each remaining guard follows the same pattern. Append its test after the previous one, watch it fail, add the guard, and rerun the set.

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.RejectsFrontPastBack ...

UTEST(StringPool, RejectsFrontInsideIndex)
{
    Arena *arena = test_arena_reset();
    bool pushed = true;
    StringRef ref = { .offset = 99, .length = 1 };
    const Memory *index = push_into_index(arena, 320, 0, 320, &pushed, &ref);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(pushed);
    EXPECT_EQ(320u, index->back);
    EXPECT_EQ(99u, ref.offset);
}
```

> [!failure] Red
> `front = 0` claims the regions end before the index does. Nothing compares `front` with the header yet, so `door` lands at `315`.

> [!success] Green
> Insert the check directly above the `front > back` check. Expect five passes.

```c file:memorymigration/memory/memory.c
    /* The regions, and therefore the pool's lower limit, start after the index. */
    if (index->front < sizeof(Memory)) {
        return false;
    }
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.RejectsFrontInsideIndex ...

UTEST(StringPool, RejectsBlockSmallerThanIndex)
{
    Arena *arena = test_arena_reset();
    bool pushed = true;
    StringRef ref = { .offset = 99, .length = 1 };
    /* Advertise one byte less than Memory; the real 320 bytes keep the red safe. */
    const Memory *index = push_into_index(arena, sizeof(Memory) - 1, 128, 320, &pushed, &ref);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(pushed);
    EXPECT_EQ(320u, index->back);
    EXPECT_EQ(99u, ref.offset);
}
```

> [!failure] Red
> The function reads `back = 320` from the real storage even though the block claims only `63` bytes, and `door` lands at `315`.

> [!success] Green
> Insert this check **before** `Memory *index = ...`. It also makes the header read safe: a block smaller than `Memory` has no `front` or `back` to read. Expect six passes.

```c file:memorymigration/memory/memory.c
/* ... inside memory_push_string ... */
    if (block.capacity < sizeof(Memory)) {
        return false;
    }
    Memory *index = (Memory *)block.base;
/* ... keep the cursor checks ... */
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.RejectsBlockSmallerThanIndex ...

UTEST(StringPool, RejectsBackPastCapacity)
{
    Arena *arena = test_arena_reset();
    bool pushed = true;
    StringRef ref = { .offset = 99, .length = 1 };
    const Memory *index = push_into_index(arena, 256, 128, 300, &pushed, &ref);
    ASSERT_TRUE(index != NULL);
    EXPECT_FALSE(pushed);
    EXPECT_EQ(300u, index->back);
    EXPECT_EQ(99u, ref.offset);
}
```

> [!failure] Red
> `back = 300` lies past the advertised `256` bytes, and `door` lands at `295`. Only the extra real bytes keep this write in bounds.

> [!success] Green
> Insert the check directly after `Memory *index = ...`. Expect seven passes.

```c file:memorymigration/memory/memory.c
    if (index->back > block.capacity) {
        return false;
    }
```

**Common failure.** A test fails at `ASSERT_TRUE(index != NULL)`: the setup failed before the push. The usual cause is passing `advertised` to `memory_init` instead of `storage`: with `sizeof(Memory) - 1` advertised, `memory_init` refuses the block. Initialize the full 320 bytes; only the push sees the smaller capacity.

### 2.3 Pin the null-block guard

A test for a null `base` can't go red safely: without a guard, the function dereferences a null pointer. Add the guard and its test together, then prove the test watches that guard with a mutation check.

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.RejectsBackPastCapacity ...

UTEST(StringPool, RejectsNullBlock)
{
    const MemoryBlock block = { .base = NULL, .capacity = 320 };
    StringRef ref = { .offset = 99, .length = 1 };
    EXPECT_FALSE(memory_push_string(block, "door", 4, &ref));
    EXPECT_EQ(99u, ref.offset);
}
```

```c file:memorymigration/memory/memory.c
/* ... inside memory_push_string, first lines ... */
    if (!block.base) {
        return false;
    }
    if (block.capacity < sizeof(Memory)) {
/* ... */
```

> [!success] Green
> Rerun `StringPool.*`: expect eight passes. **Mutation check:** temporarily change this guard's `return false;` to `return true;`. `RejectsNullBlock` fails at `EXPECT_FALSE` without touching memory. Restore it.

The function body should now read, top to bottom: null block, block smaller than `Memory`, `back` past capacity, `front` inside the index, `front` past `back`, then the terminator gap. Each check makes the next line safe: the capacity check before reading the header, and the order check before subtracting. `text` and `result` are the caller's responsibility, as with `memmove`; the helper doesn't check them.

## 3. Resolve a reference, then append into a different block

Add this declaration immediately after `memory_push_string` in `memory.h`:

```c file:memorymigration/memory/memory.h
/* ... existing memory_push_string declaration ... */
const char *memory_resolve_string(MemoryBlock block, StringRef ref);
```

Add this stub after `memory_push_string` and before `copy_field` in `memory.c`:

```c file:memorymigration/memory/memory.c
/* ... existing memory_push_string ... */
const char *memory_resolve_string(MemoryBlock block, StringRef ref)
{
    (void)block;
    (void)ref;
    return NULL;
}
/* ... existing copy_field ... */
```

### 3.1 Resolve a stored string

Append the first resolver test:

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool cases ...

UTEST(StringPool, ResolvesStoredText)
{
    Arena *arena = test_arena_reset();
    MemoryBlock block = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    ASSERT_TRUE(block.base != NULL);
    ASSERT_TRUE(memory_init(block));
    StringRef ref = {0};
    ASSERT_TRUE(memory_push_string(block, "door", 4, &ref));
    const char *text = memory_resolve_string(block, ref);
    ASSERT_TRUE(text != NULL);
    EXPECT_STREQ("door", text);
}
```

> [!failure] Red
> `ResolvesStoredText` fails safely at `ASSERT_TRUE(text != NULL)` (`Expected : true`, `Actual : false`), before `EXPECT_STREQ` reads anything.

> [!success] Green
> Fake it: replace the stub body with one line that trusts the reference completely. Rerun `StringPool.*`: expect nine passes.

```c file:memorymigration/memory/memory.c
/* ... inside memory_resolve_string ... */
    return (const char *)block.base + ref.offset;
```

### 3.2 Refuse a source reference in the destination

The fake passes because the test only asks for a reference that is correct. Migration is where a wrong one shows up. This test takes two blocks from the arena with different capacities, so the first string naturally gets a different offset in each block. Stack lifetime of `StringRef` is irrelevant: install the returned reference in the destination field, not the source reference.

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.ResolvesStoredText ...

UTEST(StringPool, MigratesBytesAndInstallsDestinationReference)
{
    Arena *arena = test_arena_reset();
    MemoryBlock source = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    MemoryBlock destination = { .base = arena_alloc(arena, 320, 16), .capacity = 320 };
    ASSERT_TRUE(source.base != NULL);
    ASSERT_TRUE(destination.base != NULL);
    ASSERT_TRUE(memory_init(source));
    ASSERT_TRUE(memory_init(destination));
    StringRef source_name = {0};
    ASSERT_TRUE(memory_push_string(source, "door", 4, &source_name));
    const char *text = memory_resolve_string(source, source_name);
    ASSERT_TRUE(text != NULL);

    struct { StringRef name; } destination_state = {0};
    ASSERT_TRUE(memory_push_string(destination, text, source_name.length,
                                   &destination_state.name));
    EXPECT_EQ(251u, source_name.offset);
    EXPECT_EQ(315u, destination_state.name.offset);
    /* Compare the pointer only; never read through a reference meant for another block. */
    EXPECT_TRUE(memory_resolve_string(destination, source_name) == NULL);
    EXPECT_STREQ("door", memory_resolve_string(destination, destination_state.name));
}
```

> [!failure] Red
> The source reference `{251, 4}` resolves in the destination too: byte `251` of the destination is before its pool, which starts at `back = 315`. The test compares the pointer with `NULL` and never reads it, so the red is `Expected : true`, `Actual : false` on that line.

> [!success] Green
> Read `back` and reject an offset below the pool. Rerun `StringPool.*`: expect ten passes.

```c file:memorymigration/memory/memory.c
/* ... inside memory_resolve_string ... */
    const Memory *index = (const Memory *)block.base;
    if (ref.offset < index->back) {
        return NULL;
    }
    return (const char *)block.base + ref.offset;
```

### 3.3 Reject references that leave the block or miss their terminator

The next three tests push `door` at `251` in a 256-byte block, then resolve a probe reference. They share a second assertion-free helper, built like `push_into_index`: it returns `false` if the setup failed and reports the resolver's answer through `resolved`.

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.MigratesBytesAndInstallsDestinationReference ...

/* Initializes 256 real bytes, pushes "door" (it lands at 251), then resolves
   probe through a block that advertises advertised_capacity bytes. No assertions,
   as in push_into_index. Returns false if setup failed. */
static bool resolve_after_door(Arena *arena, size_t advertised_capacity,
                               StringRef probe, const char **resolved)
{
    const MemoryBlock storage = { .base = arena_alloc(arena, 256, 16), .capacity = 256 };
    if (storage.base == NULL || !memory_init(storage)) {
        return false;
    }
    StringRef door = {0};
    if (!memory_push_string(storage, "door", 4, &door)) {
        return false;
    }
    const MemoryBlock advertised = { .base = storage.base, .capacity = advertised_capacity };
    *resolved = memory_resolve_string(advertised, probe);
    return true;
}

UTEST(StringPool, ResolveRejectsOffsetAtEnd)
{
    Arena *arena = test_arena_reset();
    const char *resolved = "unset";
    /* Even an empty string needs a byte at its offset for the terminator. */
    const StringRef probe = { .offset = 256, .length = 0 };
    ASSERT_TRUE(resolve_after_door(arena, 256, probe, &resolved));
    EXPECT_TRUE(resolved == NULL);
}
```

`resolved` starts as `"unset"` rather than `NULL`, so a test can't pass just because the helper never wrote it.

> [!failure] Red
> `256` is not below the pool, so the resolver returns `base + 256`, one past the end. The test only compares it.

> [!success] Green
> Insert after the pool check. Expect eleven passes.

```c file:memorymigration/memory/memory.c
    if (ref.offset >= block.capacity) {
        return NULL;
    }
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.ResolveRejectsOffsetAtEnd ...

UTEST(StringPool, ResolveRejectsLengthPastEnd)
{
    Arena *arena = test_arena_reset();
    const char *resolved = "unset";
    const StringRef probe = { .offset = 251, .length = 5 };
    ASSERT_TRUE(resolve_after_door(arena, 256, probe, &resolved));
    EXPECT_TRUE(resolved == NULL);
}
```

> [!failure] Red
> The offset is in the pool, but its terminator would be at `251 + 5 = 256`, outside the block.

> [!success] Green
> Insert after the offset check. The offset check above makes the subtraction safe. Expect twelve passes.

```c file:memorymigration/memory/memory.c
    const size_t bytes_remaining = block.capacity - ref.offset;
    if (ref.length >= bytes_remaining) {
        return NULL; /* The terminator at offset + length must fit too. */
    }
```

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.ResolveRejectsLengthPastEnd ...

UTEST(StringPool, ResolveRejectsMissingTerminator)
{
    Arena *arena = test_arena_reset();
    const char *resolved = "unset";
    /* "doo" is in range, but byte 254 holds 'r', not a terminator. */
    const StringRef probe = { .offset = 251, .length = 3 };
    ASSERT_TRUE(resolve_after_door(arena, 256, probe, &resolved));
    EXPECT_TRUE(resolved == NULL);
}
```

> [!failure] Red
> The range fits, so the resolver returns a pointer to `door` for a reference that claims three bytes.

> [!success] Green
> Replace the final `return` with the terminator check. The length check above keeps `text[ref.length]` inside the block. Do not use `strlen` to verify untrusted references: it doesn't know the range you intended to read. Expect thirteen passes.

```c file:memorymigration/memory/memory.c
    const unsigned char *text = block.base + ref.offset;
    if (text[ref.length] != '\0') {
        return NULL;
    }
    return (const char *)text;
```

### 3.4 Pin the guards that protect the header read

The resolver reads `back` from the header. A null `base` or a block smaller than `Memory` makes that read invalid, so add both guards above `const Memory *index = ...` together with their tests. Neither test can show a safe red: without the first guard the read dereferences null, and in the second fixture the offset check already rejects `251 >= 63`.

```c file:memorymigration/memory_test/memory_test.c
// ... existing StringPool.ResolveRejectsMissingTerminator ...

UTEST(StringPool, ResolveRejectsNullBlock)
{
    const MemoryBlock block = { .base = NULL, .capacity = 256 };
    const StringRef probe = { .offset = 251, .length = 4 };
    EXPECT_TRUE(memory_resolve_string(block, probe) == NULL);
}

UTEST(StringPool, ResolveRejectsBlockSmallerThanIndex)
{
    Arena *arena = test_arena_reset();
    const char *resolved = "unset";
    const StringRef probe = { .offset = 251, .length = 4 };
    ASSERT_TRUE(resolve_after_door(arena, sizeof(Memory) - 1, probe, &resolved));
    EXPECT_TRUE(resolved == NULL);
}
```

```c file:memorymigration/memory/memory.c
/* ... inside memory_resolve_string, first lines ... */
    if (!block.base) {
        return NULL;
    }
    if (block.capacity < sizeof(Memory)) {
        return NULL;
    }
    const Memory *index = (const Memory *)block.base;
/* ... keep the pool, offset, length, and terminator checks ... */
```

> [!success] Green
> Rerun `StringPool.*`: expect fifteen passes. **Mutation check:** change each new guard's `return NULL;` to `return "";`, one at a time. The matching test fails at its `EXPECT_TRUE` without reading the string. Restore both.

The resolver doesn't check `front`: it only reads, and a corrupt `front` can't move a reference outside the block. A `back` past capacity can't help a reference either, because any offset at or above that `back` also fails `ref.offset >= block.capacity`.

## What you proved

All fifteen `StringPool` tests should pass. These checks prove range containment and a terminator at the declared length, not that a forged reference points to the start of a known string allocation. The returned pointer is borrowed until the block is released or overwritten; never persist it. During migration, resolve in the source, append to the destination, and install the destination reference only on success. This demo checks state strings, not layout names. In [Lesson 14](14-dll-migration-tutorial.md), layout names are instead copied with the metadata rows into a host arena. A failed snapshot reports its reason through a separate inline `Error` output, not through a pointer into either pool.

**Predict, then verify.** In `StringPool.MigratesBytesAndInstallsDestinationReference`, change both the destination allocation size (`arena_alloc(arena, 320, 16)`) and its advertised capacity from `320` to `321`. Predict the new destination offset, adjust that one assertion, and rerun. `door` still takes five bytes including its terminator, so the destination offset is `316`; the source offset stays `251`. Restore the fixture.

**Next:** [11 · Sub-arenas](11-sub-arena-tutorial.md) (optional), or go straight to [12 · Lexer](12-lexer-tutorial.md).
