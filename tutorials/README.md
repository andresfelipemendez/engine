# Tutorial roadmap

Build toward one observable result: **you save an engine source, and a running host unloads its copy of the engine DLL, copies the new build over it, loads it, and migrates live state into it in place, without knowing either build's private C structs**. The host owns the backing pages (one large reservation per engine instance), the snapshot, and the copy plan. It never runs a compiler. Each engine build owns its layout, initialization, and normal access to its state. Building belongs to `devenv.exe` and `build.exe`. The tests prove every step of the host's reload first, by calling the same functions the host calls.

## Four programs

![devenv.exe watches source files and runs build.exe, the only program that runs a compiler. build.exe compiles the test program, and links the engine to engine_build_<unixtime>.dll, with its own PDB, and renames the DLL over out/engine.dll, one fixed name. devenv.exe runs the test program after a green build. It also opens the text editor, starts engine.exe, the host, and opens raddbg attached to it. engine.exe loads its own copy, engine_pid.dll. When engine.dll gets a new time it snapshots the old layout and state, unloads the copy, copies engine.dll over it, loads it, reads the new layout, and migrates the state itself. The tests call the same reload functions as engine.exe.](diagrams/dev-loop-programs.svg)

| Program | Source | What it does | What it never does |
| --- | --- | --- | --- |
| `build.exe` | `build.c` | Builds everything, every time: the fixtures and the test program, the engine DLL, the host. Its only flag, `build_dll`, builds just the hot-reloaded engine DLL. Exits with a status. `devenv` compiles it and runs it; you never do. | Watch files, run tests, or load the engine. |
| `devenv.exe` | `devenv.c` | **The entry point: the only program you start.** Sets up the development environment: opens the text editor, starts the host `engine.exe`, and opens raddbg attached to it (Lesson 19). Detects a changed **source file** and triggers a build (Lesson 00): it compiles `build.c`, runs `build.exe`, and then the test program. For engine sources (Lesson 18) it runs only `build.exe build_dll`, which replaces `out\engine.dll`. | Load the engine. The only file it compiles itself is `build.c`. |
| `out\engine.exe` | `host.c` | The host: the runtime. Owns the pages, copies `engine.dll` to its own `engine_<pid>.dll`, loads the copy, and ticks it. When **`engine.dll` gets a new time**, snapshots the layout and state, unloads its copy, copies the new build over it, loads it, reads the new layout, and migrates the state itself. A refused build pauses it until the next one. | Run a compiler or `build.exe`, or load `engine.dll` itself. |
| `out\memory_test.exe` | `memory_test/*.c` | Asserts. Its reload tests copy a fixture over their own `engine.dll` and call the functions `engine.exe` calls, so the tests replicate the host's behavior. | Run a compiler. |

`devenv` starts the host process but never tells it to reload. Reloads go through the disk: `build.exe` renames a finished build over `out\engine.dll`, and the host notices the new file time. So you can also start `out\engine.exe` by hand, and it behaves the same.

These are exercises, not a list of features already implemented. The library lives in `memory/` and its tests and fixtures in `memory_test/`, both at the repository root. Keep build outputs in `out/` (already ignored by git). If a later lesson uses older file signatures, use the [API mapping in Lesson 01 §7](01-platform-layer-tutorial.md#7.%20Improve%20%60devenv.c%60).

## How the lessons build and test

There is no IDE project. `build.bat` (Windows) or `build.sh` (POSIX) compiles one file, `devenv.c`; run it on a fresh clone and after changing `devenv.c`. Then start `.\devenv.exe` (POSIX: `./devenv`) once. From there, **every build is a save**: you never call `build.exe`. `devenv` starts in Lesson 00 as a small watcher, and [later lessons improve it](00-bootstrap-tutorial.md#9.%20How%20%60devenv%60%20grows) step by step. On every save it compiles `build.c`, runs the builder, and runs the C99 test program. To run one test set, call the test program with a filter. Tests use the single header [`utest.h`](https://github.com/sheredom/utest.h). Memory comes from the platform layer (`reserve_pages` / `commit_pages`), never from `malloc`, and every test begins with `Arena *arena = test_arena_reset();` on one shared arena. Files go through `platform.h`, never `stdio.h`.

To run the same tests on Linux, x64 under WSL and ARM64 on the Raspberry Pi, see [Run the tests on Linux](run-tests-on-linux.md): a script copies the checkout to both machines, and each runs its own `devenv`.

## Pick up where you left off

Open the last lesson you worked on and run its named checkpoint with `out\memory_test.exe --filter=Set.*` (or `out/memory_test`). If it passes, predict the result of the lesson's small variation before moving on. If it fails, stay with that case and compare the result to the expected red or green output. A successful build alone doesn't prove behavior, and a green test only proves its fixture.

At each red–green checkpoint, run the named test before changing the implementation. Make the smallest change that makes it pass, then rerun the earlier tests. Introduce loops and general rules when a new fixture makes the simpler version fail. Never make a failing test depend on an invalid memory access. Don't mark an unrun exercise complete.

**Coming from the Google Test version?** Do Lessons 00–04 first. Each later lesson that you already finished has a short porting checklist; port the tests, rerun them, and move on.

| Step | Lesson | Move on when… |
| --- | --- | --- |
| 00 | [Bootstrap: save a file, see the tests run](00-bootstrap-tutorial.md) | The Visual Studio projects are gone, a deliberately failing test makes `devenv` print `FAIL`, and the fixed test prints `PASS`. `devenv` reruns the tests about a second after a save, from any terminal, and runs `vcvars64.bat` only when its saved compiler paths stop working. |
| 01 | [Platform layer: pages, files, and processes](01-platform-layer-tutorial.md) | A 32 GB reservation works with only one committed page; typed buffers and paths round-trip a file without truncation; `build.c` and `devenv.c` use the tested `run_process` instead of `system()`. |
| 01a | [Enum kinds: let the compiler check them, check the edges yourself](01a-enum-validation-tutorial.md) *(optional)* | `platform_kind_name` names every kind and returns `invalid` for anything else; a `switch` that misses an enumerator and an assignment from another enum type stop the build (`/we4062 /we5286`, `-Werror=switch -Werror=enum-conversion`); a zeroed or closed `PlatformFile` is refused with `got kind none` before its handle reaches the OS. Needs Lesson 01 through §4.7. |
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
| 17 | [Builder: build everything, or only the engine DLL](17-builder-tutorial.md) | One run of the builder generates code from `.mem`, compiles the tests, the engine DLL, which it publishes under one fixed name, `out/engine.dll`, and the host `engine.exe`, even while a host runs. The host loads its own copy, `engine_<pid>.dll`. `build_dll` builds only the DLL. |
| 18 | [Reload pipeline, one shot](18-reload-pipeline-tutorial.md) | With a fixture copied over the test's own `engine.dll`: notice its new time, snapshot V1's layout and state, unload the copy, copy the new build over it, load it, read V2's layout, and have the host plan and migrate in place, or pause with V1's state intact until the next build. Then, for real: `devenv` builds the engine DLL on save, and a running `engine.exe` reloads it. |
| 19 | [`devenv`: bring up the whole environment](19-devenv-tutorial.md) | One command opens your text editor, starts `host`, and attaches raddbg to it; `start_process` is tested, and a crashed host comes back, debugger attached, on the next good save. |
| 20 | [Assets: bake the Space Kit into tables](20-asset-bake-tutorial.md) | The whole kit bakes to 153 models, 44,247 vertices, and 11 colors; a model that doesn't fit leaves the tables unchanged; `out/space_kit.pak` reads back in one read, and a pack with a different row size is refused. Needs only Lessons 00–04. |
| 21 | [A window and a triangle with sokol](21-sokol-triangle-tutorial.md) | A pinned sokol draws a triangle on Direct3D 11 with HLSL compiled at runtime, and the builder builds the window program after the tests pass. Needs only Lesson 00. |
| 22 | [Slug's first glyph: a triangle from curves](22-slug-first-glyph-tutorial.md) | Eric Lengyel's unmodified reference shaders draw a triangle from 4 curve texels, 7 band texels, and 4 vertices written by hand; one edge pixel's 25% coverage is traced through the shader and matches the screenshot. |
| 23 | [How Slug works: the shaders, ported to C and tested](23-how-slug-works-tutorial.md) | A line-for-line C port of the pixel shader agrees with a winding count on 50 random shapes and with an 8 × 8 supersampled rasterizer; `slug_add_glyph` reproduces Lesson 22's data byte for byte; dilation adds half a pixel. |
| 24 | [Text with Slug](24-slug-text-tutorial.md) | Audiowide's 94 glyphs bake into 2,418 curve texels with per-glyph band counts; coverage agrees with stb_truetype's rasterizer to a mean of 0.0072; kerned text stays sharp under a 9× zoom. |
| 25 | [SVG icons with Slug](25-slug-svg-tutorial.md) | Cubics become quadratics within a tested tolerance; an SVG bakes into colored layers, one glyph per shape, with nonzero and even-odd fills. |

## The RTS track

Lessons 00–19 build the machinery: a host that keeps engine state alive while the engine's code is rebuilt underneath it. The RTS track builds a game on it: a 3D real-time strategy game drawn with [sokol](https://github.com/floooh/sokol), using Kenney's CC0 [Space Kit](https://kenney.nl/assets/space-kit) models. Text and vector icons are drawn with [Slug](https://github.com/EricLengyel/Slug), Eric Lengyel's GPU curve renderer, whose patent he dedicated to the public domain in March 2026. Richard Fabian's *Data-Oriented Design* (2018) guides the data layout: tables of rows instead of objects, a row's existence instead of a boolean flag, and layouts chosen by how the data is read.

Four kinds of data, with different owners:

| Data | Example | Owned by | On reload |
| --- | --- | --- | --- |
| **Assets** | meshes, parts, palette; glyph and icon curves and bands | the pack file; the host loads it | nothing to do: the bytes don't change |
| **Scene** | units, buildings, orders, the tile grid | the engine's state, declared in `.mem` | migrated by Lessons 14–15 |
| **Animation** | clips (keyframe tables) and playback rows | clips in the pack; playback in the scene | playback migrates with the scene |
| **Draw list** | one row per visible part: model, matrix, color set; one row per glyph or icon layer | rebuilt by the engine every frame | discarded |

**sokol lives in the host, never in the engine.** sokol_gfx keeps its state in global variables of the program or DLL that compiles it, so a DLL unloaded on every reload would lose every GPU object it made. The engine writes the draw list as plain data, and the host submits it. That also means everything up to the draw list is testable without a window. Lessons 21–25 draw from standalone programs (`triangle.exe`, `slug_demo.exe`), which own sokol themselves; the host takes it over in Lesson 28.

Lessons 20–25 are written. Lessons 21–25 are the **Slug track**: a window, then Slug from hand-written data, its shaders ported to C and tested, text, and SVG icons. They need only Lesson 00, so you can take them before, during, or after Lessons 01–19. The rest is the plan, in order; each will get its own checkpoints when it's written.

| Step | Lesson | What it adds |
| --- | --- | --- |
| 20 | [Assets](20-asset-bake-tutorial.md) | Bake glTF into tables and a pack file. |
| 21 | [A window and a triangle](21-sokol-triangle-tutorial.md) | sokol on Direct3D 11: window, buffer, shader, pipeline, draw. |
| 22 | [Slug's first glyph](22-slug-first-glyph-tutorial.md) | What Slug's curve texture, band texture, and five vertex attributes hold, written by hand. |
| 23 | [How Slug works](23-how-slug-works-tutorial.md) | The texture builder, and the pixel shader and dilation ported to C, tested against independent answers. |
| 24 | [Text](24-slug-text-tutorial.md) | TrueType glyphs into the atlas; band counts per glyph; layout with advances, kerning, and line breaks; zoom. |
| 25 | [SVG icons](25-slug-svg-tutorial.md) | Cubic to quadratic curves; one colored layer per SVG shape; the even-odd fill rule. |
| 26 | Transforms *(planned)* | `Vec3`, quaternions, and 4×4 matrices in C99; one forward pass that turns the parts' local transforms into world matrices, tested on `turret_single`. |
| 27 | Scene tables *(planned)* | Units and buildings as rows in the engine's `.mem` state; existence tables (`Selected`, `Moving`) instead of flags; the terrain as a grid of tile bytes ("the positions have wheat", Fabian §5.5); spawning and removal; migration across a reload. |
| 28 | Renderer in the host *(planned)* | `host.c` owns sokol: it uploads the pack's vertices and indices, draws the engine's draw list instanced by model, and draws the engine's glyph and icon rows with Lessons 22–25's Slug pipeline, for the HUD and for labels above units. Shaders move to sokol-shdc, so the same source builds for Direct3D, Metal, and OpenGL. Needs Lessons 17–18. |
| 29 | Camera and selection *(planned)* | An RTS camera; a ray from the mouse to the ground; box selection that writes the `Selected` table. Slug's dilation gets its first perspective matrix here. |
| 30 | Orders and movement *(planned)* | Move orders as rows; pathfinding over the tile grid. |
| 31 | Part animation *(planned)* | Clips as keyframe tables per part, sampled each frame into the parts' local transforms. The Space Kit has no animations, so the clips are authored as data: the astronaut's walk, the turret's aim. |
| 32 | Skinned animation *(planned)* | A rigged glTF model (skins, joints, inverse bind matrices, vertex weights) baked into the same clip tables, and skinning on the GPU. The Space Kit has no rigged models; this step needs one from elsewhere. |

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

### Data-oriented design, assets, and Slug · Lessons 20–25 and the RTS track

- Richard Fabian, *Data-Oriented Design* (2018). Chapter 2 normalizes a level file into tables; read §2.3–2.4 before Lesson 20. Chapter 3 ("Existential Processing") and chapter 4 ("Component Based Objects") are the basis of the scene tables, and §5.5 ("Collective lodding") of the tile grid.
- Khronos, [glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html). §3.5 covers scenes and nodes, §3.6 buffers and accessors, §3.7 meshes and skins, and §4 the `.glb` container.
- Johannes Kuhlmann, [cgltf](https://github.com/jkuhlmann/cgltf) — the single-header glTF parser the baker uses, and only the baker.
- Eric Lengyel, ["GPU-Centered Font Rendering Directly from Glyph Outlines"](https://jcgt.org/published/0006/02/02/), *Journal of Computer Graphics Techniques* 6(2), 2017 — the Slug algorithm. Read it with ["A Decade of Slug"](https://terathon.com/blog/decade-slug.html) (2026), which lists what changed since: band splitting and supersampling removed, dynamic dilation added, color layers drawn as separate glyphs. The [reference shaders](https://github.com/EricLengyel/Slug) are MIT or Apache-2.0, and their README requires credit in any software you distribute.
- Andre Weissflog, [sokol](https://github.com/floooh/sokol) and [sokol-tools](https://github.com/floooh/sokol-tools) (sokol-shdc) — the window and graphics layer from Lesson 21 on, and the shader compiler Lesson 28 plans to use.
- Sean Barrett, [stb_truetype.h](https://github.com/nothings/stb) — reads TrueType outlines and metrics for Lesson 24, and its rasterizer is that lesson's independent check.
- Mikko Mononen, [nanosvg](https://github.com/memononen/nanosvg) — the SVG parser behind Lesson 25.

### Module loading and reload · Lessons 14 and 18

- Microsoft, [Using Run-Time Dynamic Linking](https://learn.microsoft.com/en-us/windows/win32/dlls/using-run-time-dynamic-linking) — trace `LoadLibrary`, `GetProcAddress`, and `FreeLibrary`. After unloading, don't use its exports or private tables; read the host-owned snapshots instead.
- The Open Group, [`dlopen`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/dlopen.html) — the POSIX counterpart implemented in `posix.c`. The migration planner itself shouldn't depend on either platform's loader.
