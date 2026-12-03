# Tutorial roadmap

Build toward one observable result: **you save an engine source, and a running host loads the new DLL beside the old one and migrates live state into it in place, without knowing either build's private C structs**. The host owns the backing pages (one large reservation per engine instance), the snapshot, and the copy plan. It never runs a compiler. Each engine build owns its layout, initialization, and normal access to its state. Building belongs to `devenv.exe` and `build.exe`. The tests prove every step of the host's reload first, by calling the same functions the host calls.

## Four programs

![devenv.exe watches source files and runs build.exe, the only program that runs a compiler. build.exe compiles the test program and a uniquely named engine DLL, and writes the DLL's path to current.txt. devenv.exe runs the test program after a green build. It also opens the text editor, starts host.exe, and opens raddbg attached to host.exe. host.exe polls current.txt, loads a newly named DLL beside the old one, migrates, and swaps. The tests call the same reload functions as host.exe.](diagrams/dev-loop-programs.svg)

| Program | Source | What it does | What it never does |
| --- | --- | --- | --- |
| `build.exe` | `build.c` | Builds everything, every time: the fixtures and the test program, the engine DLL, the host. Its only flag, `build_dll`, builds just the hot-reloaded engine DLL. Exits with a status. `devenv` compiles it and runs it; you never do. | Watch files, run tests, or load the engine. |
| `devenv.exe` | `devenv.c` | **The entry point: the only program you start.** Sets up the development environment: opens the text editor, starts `host.exe`, and opens raddbg attached to it (Lesson 19). Detects a changed **source file** and triggers a build (Lesson 00): it compiles `build.c`, runs `build.exe`, and then the test program. For engine sources (Lesson 18) it runs only `build.exe build_dll`, which publishes a new DLL. | Load the engine. The only file it compiles itself is `build.c`. |
| `out\host.exe` | `host.c` | The runtime. Owns the pages, loads the engine DLL, and ticks it. Detects a **newly published DLL**, loads it beside the running one, migrates the state, and swaps. | Run a compiler or `build.exe`. |
| `out\memory_test.exe` | `memory_test/*.c` | Asserts. Its reload tests publish a fixture DLL's path and call the functions `host.exe` calls, so the tests replicate the host's behavior. | Run a compiler. |

`devenv` starts the host process but never tells it to reload. Reloads go through the disk: `build.exe` writes a DLL and then one line of text naming it, and the host reads that line. So you can also start `host.exe` by hand, and it behaves the same.

These are exercises, not a list of features already implemented. Lesson 00 bootstraps using the old solution paths. [Lesson 01 §0](01-platform-layer-tutorial.md#0.%20Move%20the%20library%20and%20tests%20to%20the%20repository%20root) moves the active library to `memory/` and tests and fixtures to `memory_test/`. Keep build outputs in `out/` (already ignored by git). If a later lesson still uses the `memorymigration/` prefix or older file signatures, use the path translation in Lesson 01 §0 and the [API mapping in §7](01-platform-layer-tutorial.md#7.%20Improve%20%60devenv.c%60).

## How the lessons build and test

There is no IDE project. `build.bat` (Windows) or `build.sh` (POSIX) compiles one file, `devenv.c`; run it on a fresh clone and after changing `devenv.c`. Then start `.\devenv.exe` (POSIX: `./devenv`) once. From there, **every build is a save**: you never call `build.exe`. `devenv` starts in Lesson 00 as a small watcher, and [later lessons improve it](00-bootstrap-tutorial.md#9.%20How%20%60devenv%60%20grows) step by step. On every save it compiles `build.c`, runs the builder, and runs the C99 test program. To run one test set, call the test program with a filter. Tests use the single header [`utest.h`](https://github.com/sheredom/utest.h). Memory comes from the platform layer (`reserve_pages` / `commit_pages`), never from `malloc`, and every test begins with `Arena *arena = test_arena_reset();` on one shared arena. Files go through `platform.h`, never `stdio.h`.

## Pick up where you left off

Open the last lesson you worked on and run its named checkpoint with `out\memory_test.exe --filter=Set.*` (or `out/memory_test`). If it passes, predict the result of the lesson's small variation before moving on. If it fails, stay with that case and compare the result to the expected red or green output. A successful build alone doesn't prove behavior, and a green test only proves its fixture.

At each red–green checkpoint, run the named test before changing the implementation. Make the smallest change that makes it pass, then rerun the earlier tests. Introduce loops and general rules when a new fixture makes the simpler version fail. Never make a failing test depend on an invalid memory access. Don't mark an unrun exercise complete.

**Coming from the Google Test version?** Do Lessons 00–04 first. Each later lesson that you already finished has a short porting checklist; port the tests, rerun them, and move on.

| Step | Lesson | Move on when… |
| --- | --- | --- |
| 00 | [Bootstrap: save a file, see the tests run](00-bootstrap-tutorial.md) | The Visual Studio projects are gone, a deliberately failing test makes `devenv` print `FAIL`, and the fixed test prints `PASS`. `devenv` reruns the tests about a second after a save, from any terminal, and runs `vcvars64.bat` only when its saved compiler paths stop working. |
| 01 | [Platform layer: pages, files, and processes](01-platform-layer-tutorial.md) | The bootstrap test passes after moving `memory/` and `memory_test/` to the root. A 32 GB reservation works with only one committed page; typed buffers and paths round-trip a file without truncation; `build.c` and `devenv.c` use the tested `run_process` instead of `system()`. |
| 02 | [Arena allocation](02-arena-tutorial.md) | utest checks alignment, non-overlap, and that a failed allocation leaves the cursor unchanged. |
| 03 | [Lifetimes and the shared test arena](03-lifetimes-tutorial.md) | One reservation feeds a lifetime arena and a frame arena; a frame reset reuses the same bytes; every test starts from `test_arena_reset()`, which poisons the previous test's bytes. |
| 04 | [Watch: give `devenv` tested change detection](04-test-watch-tutorial.md) | The builder's command assembly and change detection are public and tested; the builder only builds; `devenv` runs on those functions, calls the test program only after a green build, and names the directory that changed. |
| 05 | [Run the initialization unit tests](05-memory-init-tutorial.md) | `MemoryInit` checks the initialized cursors and rejects both a null block and an undersized block. |
| 06 | [Execute a single copy operation](06-first-memory-migration-test.md) | A hand-written `CopyOp` moves `hp` after a field reorder, preserves `ammo = 12`, and rejects an out-of-bounds write. |
| 07 | [Build a copy plan from hand-written layouts](07-copy-plan-tutorial.md) | `build_copy_plan` and each helper it needs are public and test-driven on their own. The planner matches regions and fields by name, skips what the destination removed, rejects a same-size kind change, and publishes either a complete plan or nothing. |
| 08 | [Memory index at byte zero](08-memory-index-tutorial.md) | The engine puts `Engine`, `Game`, and `Editor` in fixed slots and rejects a block with room for only two markers. |
| 09 | [Describe a live block without exposing its index](09-live-layout-tutorial.md) | The host-side test uses only the description and verifies `region offset + field offset` by applying the Lesson 07 planner; `describe_game` has one test per guard. |
| 10 | [Store and migrate strings by offset](10-string-pool-tutorial.md) *(optional)* | A pool grows down from `back`; only in-range, terminated references resolve; migration works into a block with a different string offset. |
| 11 | [Reserve independent sub-arenas](11-sub-arena-tutorial.md) *(optional)* | Reservations grow up from `front`, local cursors are independent, and scratch reuse is demonstrated. |
| 12 | [Build the schema generator's starter lexer](12-lexer-tutorial.md) | Each scanner function is public and has its own tests. EOF stays EOF, a non-EOF call consumes at least one byte, and an unterminated comment becomes an error token. |
| 13a | [Parse `.mem` from a string](13-c-codegen-tutorial.md#3.%20Parse%20a%20schema%20in%20generate_memory.c) | The parser bumps a caller-owned arena once per field, rewinds on failure, parses several structs, resolves earlier types, and recognizes pointers and fixed arrays. |
| 13b | [Generate C declarations and layout files](13-c-codegen-tutorial.md#4.%20Emit%20memory.h%20one%20line%20at%20a%20time) | Emitters write into arena text, compared in memory; one platform write produces `engine_api.h`, `memory.h`, and `memory_layout.inc`; malformed or unsupported layouts are refused. |
| 14a | [Snapshot a layout and load one DLL](14-dll-migration-tutorial.md) | `snapshot_layout` publishes only on success, generated V1/V2 tables drive the planner, and a real DLL loads through the platform layer, with its copied names readable after unload. |
| 14b | [Migrate between two DLLs once](14-dll-migration-tutorial.md#5.%20Give%20each%20DLL%20its%20own%20live%20block) | Each instance reserves its block and commits what the engine reports; `migrate_block` copies all matching fields or none; the `u32` candidate is refused and V1 still reads `37`. |
| 15 | [Migrate arrays](15-array-migration-tutorial.md) | Live elements copy between different offsets; `count > capacity`, too few destination slots, and a wrapping byte size are refused. |
| 16 | [C-header AST and layout](16-ast-layout-tutorial.md) *(optional)* | `member_offset` matches the compiler's `offsetof` and `sizeof`, including tail padding. |
| 17 | [Builder: build everything, or only the engine DLL](17-builder-tutorial.md) | One run of the builder generates code from `.mem`, compiles the tests, a uniquely named engine DLL whose path it publishes, and `host.exe`, even while a host runs. `build_dll` builds only the DLL. |
| 18 | [Reload pipeline, one shot](18-reload-pipeline-tutorial.md) | With a fixture DLL's path published by the test: notice it, snapshot V1 layout and state, load V2 beside V1, plan, migrate in place, and swap, or roll back with V1 untouched. Then, for real: `devenv` builds the engine DLL on save, and a running `host` reloads what was published. |
| 19 | [`devenv`: bring up the whole environment](19-devenv-tutorial.md) | One command opens your text editor, starts `host`, and attaches raddbg to it; `start_process` is tested, and a crashed host comes back, debugger attached, on the next good save. |

In Obsidian, enable the community plugin [Codeblock Customizer](https://github.com/mugiwara85/CodeblockCustomizer#header) to display a file path as part of the code block. Without the plugin, the path is still visible in the Markdown source on the opening fence (`file:…`). Commands, sample output, and grammar examples don't have file headers.

In snippets for an existing file, `// ... (your existing ...)` marks code to keep. Use those lines to locate the edit; don't replace the omitted code with comments. Snippets for a new or complete replacement file show the file contents without omission markers.

## References and further reading

### Build tools and tests · Lessons 00, 04, and 17

- Tsoding, [nob.h](https://github.com/tsoding/nob.h) — the "no build" idea behind `build.c`: the build script is a C program compiled by the compiler it drives. nob rebuilds itself when its source changes; here `devenv` compiles `build.c` before every full build.
- Neil Henning, [utest.h](https://github.com/sheredom/utest.h) — the test header. Read its README's list of assertion macros; note which ones stop a test (`ASSERT_*`) and which keep going (`EXPECT_*`).

### Byte-level layout · Lessons 05–09, 15, and 16

- WG14, [C99 committee draft with technical corrigenda (N1256)](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1256.pdf) — use §6.7.2.1 to check where a compiler may insert struct padding, §7.17 for `offsetof`, and §7.21.2 for the different overlap rules of `memcpy` and `memmove`. This is a reference for specific questions, not a cover-to-cover prerequisite.

### Pages, arenas, and lifetimes · Lessons 01–03, 10, and 11

- Microsoft, [`VirtualAlloc`](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc) — the difference between reserving addresses and committing pages, and why committed pages still get physical memory only on first touch.
- The Open Group, [`mmap`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/mmap.html) and [`mprotect`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/mprotect.html) — the POSIX counterparts used by `posix.c`.
- Chris Wellons, [Arena allocator tips and tricks](https://nullprogram.com/blog/2023/09/27/) — compare its pointer cursor with the `base` + `used` model in [Lesson 02](02-arena-tutorial.md). In both, check that padding and payload fit before advancing the cursor.
- Ryan Fleury, [Untangling Lifetimes: The Arena Allocator](https://www.rfleury.com/p/untangling-lifetimes-the-arena-allocator) — why to group allocations that are reclaimed together. Lesson 03 applies it to lifetime and frame arenas and to the shared test arena.

### Scanning, parsing, and ASTs · Lessons 12, 13, and 16

- Robert Nystrom, *Crafting Interpreters*, [Scanning](https://craftinginterpreters.com/scanning.html) — follow `start` and `current` as the scanner consumes a token. Compare its cursor model with the C lexer's byte offsets, not its implementation language or grammar.
- Robert Nystrom, *Crafting Interpreters*, [Representing Code](https://craftinginterpreters.com/representing-code.html) — see how a grammar turns into a data structure. Compare its expression tree with Lesson 16's much smaller model.

### Module loading and reload · Lessons 14 and 18

- Microsoft, [Using Run-Time Dynamic Linking](https://learn.microsoft.com/en-us/windows/win32/dlls/using-run-time-dynamic-linking) — trace `LoadLibrary`, `GetProcAddress`, and `FreeLibrary`. After unloading, don't use its exports or private tables; read the host-owned snapshots instead.
- The Open Group, [`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html) — the POSIX counterpart implemented in `posix.c`. The migration planner itself shouldn't depend on either platform's loader.
