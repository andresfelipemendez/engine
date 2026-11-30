# 00b · Run the memory unit tests in Test Explorer

> [!info] What you'll accomplish
> 🧪 **Run** your first `memory_init` test.
>
> 🛡️ **Reject** null and undersized blocks without writing a header.

Complete [the static library and Google Test setup](00a-memory-library-tutorial.md) first. Open `memorymigration/memorymigration.slnx` from the repository root and use **Debug | x64**. Google Test provides the runner; don't add a `main`.

**Where this fits in migration.** The host supplies writable bytes; engine-side initialization gives those bytes a structure. Here the test plays the host and checks the simplest header before there are any regions to migrate. In Step 02, initialization will reserve regions as well; in Step 06, the destination DLL initializes its own block before the host copies values into it.

## 1. Initialize one valid block

If `memorymigration/memory_test/test.cpp` still contains only template code, replace it with the following. If it already has a `MemoryInit` group, use the existing cases and add only missing checks; do not overwrite later tests. If your `Memory` already includes `regions`, use the [Step 02 cursor expectations](02-memory-index-tutorial.md#3.%20Require%20the%20other%20regions%20before%20adding%20a%20loop) rather than reverting to the header-only fixture. A fatal assertion returns from `CheckCursors`, so the calling test still frees its allocation ([Google Test assertion behavior](https://google.github.io/googletest/reference/assertions.html)).

```c file:memorymigration/memory_test/test.cpp
#include "pch.h"
#include "memory.h"
#include <stdlib.h>

static void CheckCursors(MemoryBlock block)
{
    /* Do not read the header unless initialization succeeded. */
    ASSERT_TRUE(memory_init(block));
    const Memory *index = (const Memory *)block.base;
    EXPECT_EQ(sizeof(Memory), index->front);
    EXPECT_EQ(block.capacity, index->back);
}

TEST(MemoryInit, SetsCursors)
{
    const size_t capacity = 256;
    MemoryBlock block = {
        .base = (unsigned char *)malloc(capacity),
        .capacity = capacity,
    };
    ASSERT_TRUE(block.base != NULL);
    CheckCursors(block);
    free(block.base);
}
```

> [!failure] Red
> Build `memory_tests` and run `MemoryInit.SetsCursors` in Test Explorer. The stub returns `false`, so `ASSERT_TRUE(memory_init(block))` fails. No header is read on failure.

> [!success] Green
> In `memorymigration/memory/memory.c`, replace the stub body with these lines. At this checkpoint the caller supplies valid storage. The header is the only occupied part of the block.

```c file:memorymigration/memory/memory.c
bool memory_init(MemoryBlock block)
{
    Memory *index = (Memory *)block.base;
    *index = (Memory){.front = sizeof(Memory), .back = block.capacity};
    return true;
}
```

Run the test again: `front` points just past the header and `back` is the full capacity.

## 2. Reject a block that's too small

Append this case to `test.cpp`. The real stack allocation can hold a full header; only the advertised capacity is smaller. That keeps the first failing run safe while still testing the contract.

```c file:memorymigration/memory_test/test.cpp
// ... (your existing MemoryInit.SetsCursors test)

TEST(MemoryInit, RejectsUndersizedBlock)
{
    Memory storage = {0};
    /* Give initialization one byte less than it needs for the header. */
    MemoryBlock block = {
        .base = (unsigned char *)&storage,
        .capacity = sizeof(storage) - 1,
    };
    EXPECT_FALSE(memory_init(block));
}
```

> [!failure] Red
> The function returns `true`.

> [!success] Green
> Insert this guard before the write to `index` and rerun both cases.

```c file:memorymigration/memory/memory.c
bool memory_init(MemoryBlock block)
{
    if (block.capacity < sizeof(Memory)) {
        return false;
    }

    // ... (keep the Memory header write and return true)
}
```

## 3. Reject a null address before writing

The current implementation would dereference a null pointer. Don't deliberately execute that undefined behavior. Add a temporary `if (!block.base) { return true; }` branch before the cast so the next test can **fail safely**. Append this case:

```c file:memorymigration/memory_test/test.cpp
// ... (your existing MemoryInit.RejectsUndersizedBlock test)

TEST(MemoryInit, RejectsNullBlock)
{
    MemoryBlock block = {.base = NULL, .capacity = 256};
    EXPECT_FALSE(memory_init(block));
}
```

> [!failure] Red
> `RejectsNullBlock` reports `true`.

> [!success] Green
> Return `false` instead, then combine the two guards as `if (!block.base || block.capacity < sizeof(Memory)) { return false; }`. Rebuild and run `MemoryInit`: expect three passes.

| If you see… | Check… |
| --- | --- |
| Cannot open `memory.h` (or wrong `Memory` definition) | Add `$(ProjectDir)..\memory` to the test project's include directories. |
| Unresolved `memory_init` | Check the project reference, that `memory.c` builds in `memory`, and that the header has C linkage guards. |
| No tests discovered | Build the test project successfully, then check the Google Test adapter and package restore. |

**Predict, then verify.** In the header-only fixture, temporarily change `capacity` in `MemoryInit.SetsCursors` from `256` to `512`. Predict which cursor changes before rerunning: `front` stays at `sizeof(Memory)` and `back` becomes `512`. Restore the capacity and rerun the group. This checks your understanding of what each cursor measures, not just whether the solution builds.

Move on once valid storage initializes and both invalid inputs are rejected. Add [01 · First memory migration test](01-first-memory-migration-test.md) alongside these cases, not in a new project.
