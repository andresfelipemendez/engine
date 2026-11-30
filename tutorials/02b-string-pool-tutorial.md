# 02b · Store and migrate strings by offset

> [!info] What you'll accomplish
> 🧵 **Store** strings and their terminators by growing the pool down from `back`.
>
> ➡️ **Migrate** the bytes and install a new reference in the destination.

Finish [Step 02](02-memory-index-tutorial.md) first.

**Where this fits in migration.** A scalar's bytes can be copied directly; a string reference points to bytes stored elsewhere in its block. Even an in-range source offset may name the wrong bytes in the destination. This optional lesson establishes the pattern used again for arena-backed arrays in [Step 07](07-array-migration-tutorial.md): move the bytes, then install a destination reference.

In this exercise, `front` continues to mark the end of the upward-growing regions. `back` becomes the start of the occupied string pool: adding a string moves it toward `front`. The host still owns the block. `StringRef` is a pair of byte counts (`offset` from the block base, `length` excluding the terminating zero), not a pointer.

Work from the repository root. Build **Debug | x64** in `memorymigration/memorymigration.slnx`. `memorymigration/memory/memory.c` builds into `memory.lib`; the C++20 Google Test project links it and compiles `memorymigration/memory_test/test.cpp`. Use Test Explorer to run each named case. These are proposed edits, not APIs already provided by the library.

## 1. Append two strings from the back

Keep the existing `StringRef` in the checkout’s `memory.h`. If your Step 02 header does not have it yet, add the type shown below immediately after `MemoryBlock`, inside the C linkage guards. Add the function declaration immediately after `memory_init`. The caller supplies readable text with at least `length` bytes; it doesn't need to supply a terminating zero. This helper operates on an initialized block.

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

Append a case to `test.cpp`. Put `<cstdlib>` and `<cstring>` after the existing includes if not already available. The helper keeps the assertions separate from ownership: a fatal assertion returns from the helper, then the `TEST` still frees the block.

```c file:memorymigration/memory_test/test.cpp
// ... existing tests ...
static void CheckStringAppend(MemoryBlock block)
{
    ASSERT_TRUE(memory_init(block));
    Memory *index = (Memory *)block.base;
    const size_t original_front = index->front;
    StringRef door = {};
    StringRef open = {};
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

TEST(StringPool, AppendsFromBack)
{
    MemoryBlock block = {.base = (unsigned char *)malloc(256), .capacity = 256};
    ASSERT_NE(nullptr, block.base);
    CheckStringAppend(block);
    free(block.base);
}
```

> [!failure] Red
> Build and run `StringPool.AppendsFromBack`. The first `memory_push_string` returns `false`.

> [!success] Green
> Replace just the stub body with the code below. Keep `<string.h>` in `memory.c` for `memmove`.

```c file:memorymigration/memory/memory.c
/* ... inside memory_push_string ... */
    if (!block.base || block.capacity < sizeof(Memory) || !text || !result) {
        return false;
    }
    Memory *index = (Memory *)block.base;
    if (index->back > block.capacity) {
        return false;
    }
    if (index->front < sizeof(Memory) || index->front > index->back) {
        return false;
    }
    const size_t gap = index->back - index->front;
    if (length >= gap) {
        return false; /* Need one more byte for the terminator. */
    }

    const size_t stored_bytes = length + 1;
    const size_t offset = index->back - stored_bytes;
    unsigned char *slot = block.base + offset;
    memmove(slot, text, length);
    slot[length] = '\0';
    index->back = offset;
    *result = (StringRef){.offset = offset, .length = length};
    return true;
```

`256` (previous `back`) minus `5` (`4` text bytes plus `1` terminator) gives `251`. The second append uses the updated `back`, so `251 − 5 = 246`. `length < gap` proves both that `length + 1` won't overflow and that the resulting slot won't cross `front`. `memmove` also permits overlapping byte ranges ([C99 draft §7.21.2.2](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf)). If `door.offset` is `252`, check whether you reserved space for its terminator.

![One cell per byte: door starts at 0xFB after the first append, then open starts at 0xF6. Each string occupies five cells, including its terminator.](diagrams/string-pool.svg)

Trace `back` from right to left before running `StringPool.AppendsFromBack`. The second append must move `back` to the start of `open`, not to the terminator of `door` or the start of the free gap.

## 2. Make the collision boundary explicit

Append these two independent cases. Set `front` to `240` **only in the fixture** to simulate other reservations. One test fills the entire gap including the terminator; the other asks for the same gap without room for that terminator. This is a regression checkpoint for the guard you already wrote, so both should pass.

```c file:memorymigration/memory_test/test.cpp
// ... existing StringPool.AppendsFromBack ...
static void CheckStringGap(MemoryBlock block, bool should_fit)
{
    ASSERT_TRUE(memory_init(block));
    Memory *index = (Memory *)block.base;
    index->front = 240;
    StringRef ref = {.offset = 99, .length = 1};
    const char text[] = "0123456789abcdef";
    if (should_fit) {
        ASSERT_TRUE(memory_push_string(block, text, 15, &ref));
        EXPECT_EQ(240u, ref.offset);
        EXPECT_EQ(240u, index->back);
        EXPECT_EQ(0, block.base[255]);
    } else {
        EXPECT_FALSE(memory_push_string(block, text, 16, &ref));
        EXPECT_EQ(256u, index->back);
        EXPECT_EQ(99u, ref.offset);
        EXPECT_EQ(1u, ref.length);
    }
    EXPECT_EQ(240u, index->front);
}

TEST(StringPool, FitsExactlyWithTerminator)
{
    MemoryBlock block = {.base = (unsigned char *)malloc(256), .capacity = 256};
    ASSERT_NE(nullptr, block.base);
    CheckStringGap(block, true);
    free(block.base);
}

TEST(StringPool, RejectsTextThatLeavesNoTerminatorSpace)
{
    MemoryBlock block = {.base = (unsigned char *)malloc(256), .capacity = 256};
    ASSERT_NE(nullptr, block.base);
    CheckStringGap(block, false);
    free(block.base);
}
```

The gap is `256 − 240 = 16` bytes. A length of `15` uses all 16 bytes with the terminator; a length of `16` needs 17. If the rejection test fails, check the `>=` comparison and make sure it runs **before** any updates.

## 3. Resolve a reference, then append into a different block

Add `const char *memory_resolve_string(MemoryBlock block, StringRef ref);` immediately after `memory_push_string` in `memory.h`. Add this stub after `memory_push_string` and before `copy_field` in `memory.c`: `const char *memory_resolve_string(MemoryBlock block, StringRef ref) { (void)block; (void)ref; return NULL; }` (use the normal multiline layout in your source).

Append the following tests. The second test uses different initialized capacities so the first string naturally gets a different offset in each block. Stack lifetime of `StringRef` is irrelevant: install the returned reference in the destination field, not the source reference.

```c file:memorymigration/memory_test/test.cpp
// ... existing StringPool cases ...
static void CheckResolve(MemoryBlock block)
{
    ASSERT_TRUE(memory_init(block));
    StringRef ref = {};
    ASSERT_TRUE(memory_push_string(block, "door", 4, &ref));
    const char *text = memory_resolve_string(block, ref);
    ASSERT_NE(nullptr, text);
    EXPECT_STREQ("door", text);

    // Reject an offset outside the pool without touching it.
    EXPECT_EQ(nullptr, memory_resolve_string(block, {.offset = 0, .length = 4}));
    // Even an empty string needs a byte at its offset for the terminator.
    EXPECT_EQ(nullptr, memory_resolve_string(block, {.offset = 256, .length = 0}));
    EXPECT_EQ(nullptr, memory_resolve_string(block, {.offset = 251, .length = 5}));
    block.base[255] = 'x';
    EXPECT_EQ(nullptr, memory_resolve_string(block, ref));
}

TEST(StringPool, ResolvesOnlyTerminatedRangesInPool)
{
    MemoryBlock block = {.base = (unsigned char *)malloc(256), .capacity = 256};
    ASSERT_NE(nullptr, block.base);
    CheckResolve(block);
    free(block.base);
}

static void CheckStringMigration(MemoryBlock source, MemoryBlock destination)
{
    ASSERT_NE(nullptr, source.base);
    ASSERT_NE(nullptr, destination.base);
    ASSERT_TRUE(memory_init(source));
    ASSERT_TRUE(memory_init(destination));
    StringRef source_name = {};
    ASSERT_TRUE(memory_push_string(source, "door", 4, &source_name));
    const char *text = memory_resolve_string(source, source_name);
    ASSERT_NE(nullptr, text);

    struct { StringRef name; } destination_state = {};
    ASSERT_TRUE(memory_push_string(destination, text, source_name.length,
                                   &destination_state.name));
    EXPECT_EQ(251u, source_name.offset);
    EXPECT_EQ(315u, destination_state.name.offset);
    EXPECT_EQ(nullptr, memory_resolve_string(destination, source_name));
    EXPECT_STREQ("door", memory_resolve_string(destination, destination_state.name));
}

TEST(StringPool, MigratesBytesAndInstallsDestinationReference)
{
    MemoryBlock source = {.base = (unsigned char *)malloc(256), .capacity = 256};
    MemoryBlock destination = {.base = (unsigned char *)malloc(320), .capacity = 320};
    CheckStringMigration(source, destination);
    free(destination.base);
    free(source.base);
}
```

> [!failure] Red
> Run `ResolvesOnlyTerminatedRangesInPool` first; it fails safely at `ASSERT_NE(nullptr, text)`.

> [!success] Green
> Replace the resolver stub body with the following and rerun the `StringPool` suite. Do not use `strlen` to verify untrusted references: it doesn't know the range you intended to read.

```c file:memorymigration/memory/memory.c
/* ... inside memory_resolve_string ... */
    if (!block.base || block.capacity < sizeof(Memory)) {
        return NULL;
    }
    const Memory *index = (const Memory *)block.base;
    if (index->back > block.capacity || index->front > index->back ||
        index->front < sizeof(Memory)) {
        return NULL;
    }
    if (ref.offset < index->back || ref.offset >= block.capacity) {
        return NULL;
    }
    const size_t bytes_remaining = block.capacity - ref.offset;
    if (ref.length >= bytes_remaining) {
        return NULL; /* The terminator at offset + length must fit too. */
    }
    const unsigned char *text = block.base + ref.offset;
    if (text[ref.length] != '\0') {
        return NULL;
    }
    return (const char *)text;
```

All five `StringPool` tests should pass. These checks prove range containment and a terminator at the declared length, not that a forged reference points to the start of a known string allocation. The returned pointer is borrowed until the block is released or overwritten; never persist it. During migration, resolve in the source, append to the destination, and install the new reference only on success. This demo checks state strings, not layout names. In [Step 06](06-dll-migration-tutorial.md), layout names are instead copied with the metadata rows into a host arena. A failed snapshot reports its reason through a separate inline `Error` output, not through a pointer into either pool.

**Predict, then verify.** In `StringPool.MigratesBytesAndInstallsDestinationReference`, change both the destination allocation size and its advertised capacity from `320` to `321`. Predict the new destination offset, adjust that one assertion, and rerun. `door` still takes five bytes including its terminator, so the destination offset is `316`; the source offset stays `251`. Restore the fixture. Next, try [02c · Sub-arenas](02c-sub-arena-tutorial.md).
