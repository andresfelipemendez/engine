# Tutorial roadmap

Build toward one observable result: **a host migrates live state between two engine builds without knowing their private C structs**. The host owns the backing memory and the copy plan. Each engine build owns its layout, initialization, and normal access to its state. At the DLL boundary, the host asks each build for its snapshot byte count, then supplies a fresh arena, a layout output, and an inline `Error` output. Tables and names belong to the snapshot arena once copied; no snapshot depends on the DLL staying loaded. Earlier in-process tests keep their fixtures alive directly.

These are exercises, not a list of features already implemented. The current [`memory` project](../memorymigration/memory/memory.vcxproj) contains the allocator, migration prototype, lexer, and prototype schema parser. Step 05 adds the `devenv --generate` path; Step 06 adds the snapshot and DLL exercises.

Start at 00a. Verify library behavior with C-style Google Test cases in Test Explorer. Use unit tests for allocation, parsing, layout descriptions, and copy planning; use Windows integration tests only when you actually load DLLs. Keep implementation and build-tool sources in `memorymigration/memory/`, and tests and their fixtures in `memorymigration/memory_test/`. Reuse `memorymigration/memorymigration.slnx`. The generator and DLL fixtures have command-line build steps, but they do not need a separate project. Keep their disposable outputs under `memory_test/build/` and out of version control.

## Pick up where you left off

Open the last lesson you worked on and run its named checkpoint in the existing test project. If it passes, explain or predict the result of the lesson's small variation before moving on. If it fails, stay with that case and compare the result to the expected red or green output. A successful build alone doesn't prove behavior, and a green test only proves its fixture.

At each red–green checkpoint, run the named test before changing the implementation. Make the smallest change that makes it pass, then rerun the earlier tests. Introduce loops and general rules when a new fixture makes the simpler version fail. Never make a failing test depend on an invalid memory access. If you want to track progress between sessions, note the lesson, test you ran, exact result, and next question; don't mark an unrun exercise complete.

| Step | Lesson | Move on when… |
| --- | --- | --- |
| 00a | [Set up the memory library and Google Test](00a-memory-library-tutorial.md) | `memory.lib` builds as C and the `memory_tests` project links it. |
| 00b | [Run the initialization unit tests](00b-google-test-tutorial.md) | `MemoryInit` checks the initialized cursors and rejects both a null block and an undersized block. |
| 01 | [Execute a single copy operation](01-first-memory-migration-test.md) | A hand-written `CopyOp` moves `hp` after a field reorder, preserves `ammo = 12`, and rejects an out-of-bounds write. |
| 01a | [Build a copy plan from hand-written layouts](01a-copy-plan-tutorial.md) | `build_copy_plan` and each helper it needs (`find_field`, `fields_compatible`, `range_fits`, `storage_size`, `valid_layout`, `find_region`) are public and test-driven on their own. The planner matches regions and fields by name, skips what the destination removed, rejects a same-size kind change and tests each layout-validation rule, and publishes either a complete plan or nothing. Applying the plan moves `hp = 37` and keeps `ammo = 12`. No generator, DLLs, or platform allocation. |
| 02 | [Memory index at byte zero](02-memory-index-tutorial.md) | The engine puts `Engine`, `Game`, and `Editor` in fixed slots, reads `Game` directly at `regions[REGION_GAME]`, and rejects blocks too small for all three regions. |
| 02a | [Describe a live block without exposing its index](02a-live-layout-tutorial.md) | Grow a region before `Game` so `Game` moves while `hp` stays at the same offset *within* it. The engine pairs its actual region offsets with field metadata. The host-side test uses only the description and verifies `region offset + field offset` by applying the Step 01a planner. It never reads `Memory` directly. |
| 03 | [Arena allocation](03-arena-tutorial.md) | Google Test checks alignment, non-overlap, and that a failed allocation leaves the cursor unchanged. |
| 04 | [Build the schema generator’s starter lexer](04-lexer-tutorial.md) | Each scanner function (`peek`, `token`, the byte classes, `name_kind`, `skip_trivia`, `lexer_next`) is public and has its own Google Test cases. once the cursor is at the end, EOF leaves it there; a non-EOF call consumes at least one byte, a high byte never looks like EOF, and an unterminated comment becomes an error token. Step 05 reuses the same `lexer.c`; the host never runs it during migration. |
| 05a | [Parse `.mem` from a string](05-c-codegen-tutorial.md#3.%20Parse%20one%20struct%20in%20generate_memory.c) | `ParseSchema` accepts the string fixture and rejects an unknown kind. The file-to-file checkpoint comes in 05b. |
| 05b | [Generate the layout files](05-c-codegen-tutorial.md#4.%20Emit%20memory.h%20one%20line%20at%20a%20time) | Each emitter, `read_schema`, and `copy_template` has its own tests, and the four `devenv --generate` acceptance commands produce `engine_api.h`, `memory.h`, and `memory_layout.inc` for both schemas and reject the invalid one. Compiling those outputs is Step 06 §3. |
| 05c | [Parse an arena-backed `.mem` document](05c-schema-document-tutorial.md) | After 05a, replace the field cap with arena allocation, parse multiple definitions, resolve earlier types, and compile a generated header with a nested value, fixed array, and pointer. This is a language extension, not a prerequisite for the scalar DLL exercise. |
| 06a | [Snapshot a layout and load one DLL](06-dll-migration-tutorial.md) | Work through §§1–4. `arena_push` measures what it fills; `snapshot_layout` publishes the rows, names, and cursor only on success. The generated V1/V2 tables drive the planner. A real DLL loads through the platform layer, its version and exports are checked, and its copied names and inline error message are readable after `FreeLibrary`. |
| 06b | [Migrate between two DLLs once](06-dll-migration-tutorial.md#5.%20Give%20each%20DLL%20its%20own%20live%20block) | Each instance owns a host block the engine initializes, plus a live layout whose region offset comes from the engine's index. `migrate_block` copies all matching fields or none. V2 reads `hp = 37` and `ammo = 12` through its own code, also after V1 unloads; the `u32` candidate is refused and V1 still reads `37`. No watcher or reload loop yet. |
| 07a | [Migrate an inline array](07-array-migration-tutorial.md) | The existing Google Test suite proves that live values copy and the extra destination slot keeps its default. |
| 07b | [Copy live elements between reserved ranges](07-array-migration-tutorial.md#2.%20Arena-backed%20arrays%3A%20move%20the%20contents%20and%20rebuild%20the%20reference) | A unit test copies only live elements between different offsets, then rejects `count > capacity`. Allocation and installation of the destination reference are later integration steps. |

In Obsidian, enable the community plugin [Codeblock Customizer](https://github.com/mugiwara85/CodeblockCustomizer#header) to display a file path as part of the code block. Without the plugin, the path is still visible in the Markdown source on the opening fence (`file:…`). Commands, sample output, and grammar examples don't have file headers.

In snippets for an existing file, `// ... (your existing ...)` marks code to keep. Use those lines to locate the edit; don't replace the omitted code with comments. Snippets for a new or complete replacement file show the file contents without omission markers.

## References and further reading

### Tests and byte-level layout · Steps 00–02, 07, and 08

- GoogleTest, [Primer](https://google.github.io/googletest/primer.html) — read the assertions and simple tests sections before writing the first fixture. Notice why a fatal `ASSERT_*` belongs before a dependent read, while an `EXPECT_*` lets the test keep checking independent facts.
- WG14, [C99 committee draft with technical corrigenda (N1256)](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) — use §6.7.2.1 to check where a compiler may insert struct padding, §7.17 for `offsetof`, and §7.21.2 for the different overlap rules of `memcpy` and `memmove`. This is a reference for specific questions, not a cover-to-cover prerequisite.

### Arenas and lifetimes · Steps 02b, 02c, and 03

- Chris Wellons, [Arena allocator tips and tricks](https://nullprogram.com/blog/2023/09/27/) — compare its pointer cursor with the `base` + `used` model in [Step 03](03-arena-tutorial.md#References%20and%20further%20reading). In both, check that padding and payload fit before advancing the cursor.
- Ryan Fleury, [Untangling Lifetimes: The Arena Allocator](https://www.rfleury.com/p/untangling-lifetimes-the-arena-allocator) — why to group allocations that are reclaimed together. Apply that idea to the persistent and scratch ranges in Step 02c.
- Microsoft, [`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc) — see the distinction between reserving addresses and committing pages. This belongs to the Windows host’s backing-storage policy, not to the arena’s slice-allocation logic.

### Scanning, parsing, and ASTs · Steps 04, 05, and 08

- Robert Nystrom, *Crafting Interpreters*, [Scanning](https://craftinginterpreters.com/scanning.html) — follow `start` and `current` as the scanner consumes a token. The book uses Java and Lox; compare its cursor model with the C lexer’s byte offsets, not its implementation language or grammar.
- Robert Nystrom, *Crafting Interpreters*, [Representing Code](https://craftinginterpreters.com/representing-code.html) — see how a grammar turns into a data structure. Compare its expression tree with Step 08’s much smaller model: a list of struct declarations, each with a list of fields.

### Module loading · Step 06

- Microsoft, [Using Run-Time Dynamic Linking](https://learn.microsoft.com/en-us/windows/win32/dlls/using-run-time-dynamic-linking) — trace `LoadLibrary`, `GetProcAddress`, and `FreeLibrary`. After unloading, don't use its exports or private tables; read the host-owned snapshots instead.
- The Open Group, [`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html) — the POSIX counterpart for a future platform implementation. Compare where loader handles and symbol lookups belong; the migration planner itself shouldn’t depend on either platform’s loader.

## Optional side lessons

- [02b · Store and migrate strings by offset](02b-string-pool-tutorial.md): try after Step 02. Grow a pool down from `back`, resolve only in-range references with a terminator, and test migration into a block with a different string offset.
- [02c · Reserve and use independent sub-arenas](02c-sub-arena-tutorial.md): try after Step 02. Grow reservations up from `front`, test independent local cursors, and demonstrate scratch reuse.
- [08 · C-header AST and layout](08-ast-layout-tutorial.md): run the `MemberLayout` tests after setup in Step 00a. They compare your alignment calculation against the compiler's `sizeof` and `offsetof`. The optional parser sketch also needs the lexer through Step 05 §2; it isn't required for the main `.mem` path.
