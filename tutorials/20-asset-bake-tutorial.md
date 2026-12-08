# 20 · Assets: bake the Space Kit into tables

> [!info] What you'll accomplish
> 📦 **Move** Kenney's Space Kit into `assets/space_kit/`, with a manifest whose line numbers are the model numbers.
>
> 🧾 **Design** the asset tables from what the kit actually contains: models, parts, part meshes, vertices, indices, and an 11-color palette.
>
> 🔧 **Parse** each `.glb` with cgltf, allocating only from a scratch arena, and repair a defect that every file in the kit has.
>
> 🔴 **Test-drive** `asset_bake_glb` on real files: one tile, an astronaut whose limbs share vertex lists, and a turret three levels deep.
>
> 💾 **Write** the tables to `out/space_kit.pak`, and load them back with one read and no parsing.
>
> 🏗️ **Bake** on every full build, so saving a model or the manifest rebuilds the pack.

**Prerequisites.** Lessons [00](00-bootstrap-tutorial.md) through [04](04-test-watch-tutorial.md). You need, from Lesson 01, `open_file`, `create_file`, `read_file`, `write_file`, `close_file`, and `create_directory`, with `ByteView`, `ByteBuffer`, `PathView`, `PATH_VIEW`, and `BYTE_VIEW`; from Lesson 02, `arena_init` and `arena_alloc`; from Lesson 03, `test_arena_reset()`; from Lesson 04, the builder's test file list and `devenv`'s watched directories. Nothing here needs Lessons 05–19, so you can do this lesson right after 04. §10 adds a step to the builder; if you've done Lesson 17, it goes next to `build_engine`.

Paths are relative to the repository root: library code in `memory/`, tests in `memory_test/`.

## Where this fits

Lessons 00–19 build an engine that can replace its own code while it runs. A game needs content too. This lesson starts the RTS track listed in the [roadmap](README.md#The%20RTS%20track), with the read-only content: meshes, part hierarchies, and colors.

The engine's live state is migrated by the Lesson 14 machinery, but assets never need migrating. They're data the build produces from files, and a rebuilt engine reads the same bytes. So this lesson writes them to a separate file, a **pack**, that the host will load into its own pages and the engine will index. The engine never parses glTF, and neither does the host. Only the baker does, inside `build.exe` and the tests.

Richard Fabian's *Data-Oriented Design* (2018) is the reference for the design decisions. The chapters this lesson uses are 1 ("Data is not the problem domain"), 2 (normalizing data into tables), and 8.4 (tables). Section numbers below are the book's.

Here is every file this lesson touches:

| File | What changes | Compiled into |
| --- | --- | --- |
| `assets/space_kit/*.glb`, `License.txt`, `models.txt` | the kit and its manifest (moved and new) | nothing: data |
| `third_party/cgltf/cgltf.h` | the glTF parser (downloaded) | via `cgltf_impl.c` |
| `memory/asset_pack.h`, `asset_pack.c` | the tables, `read_asset_file`, the pack format | the test program, `build.exe`, later `engine.exe` |
| `memory/asset_bake.h`, `asset_bake.c`, `cgltf_impl.c` | the baker | the test program, `build.exe` |
| `memory_test/asset_test.c` | the tests | the test program |
| `build.c` | the `bake_assets` step | `build.exe` |
| `devenv.c` | watches `assets/space_kit` | `devenv.exe` |

## 1. What's in the kit

Before designing anything, look at the data. Fabian §1.3 ("Data and statistics") argues that the shape and the counts of your real data should drive the design, not a model of the problem domain. I surveyed all 153 `.glb` files you copied, reading their JSON and counting. These are the facts, and what each one decides:

| What the files contain | What the bake does about it |
| --- | --- |
| 153 models, 2.4 MB. CC0 license. | One manifest line per model; the line number is the model number. |
| No textures, no images. Every primitive has `TEXCOORD_0`, but nothing reads it. | Drop texture coordinates. A vertex is a position, a normal, and a color. |
| 463 material records, but only **11 distinct colors** (`metal`, `metalDark`, `metalRed`, `dark`, `rock`, ...). All use `KHR_materials_unlit`, a flat color. | A palette of 11 RGBA8 colors, and one byte per vertex naming its row. |
| No skins and no animations. The astronauts and the alien are six rigid parts each: arms, legs, body, head. | Keep the node tree as **parts**, so animation can move parts. Skinning needs a rigged model from elsewhere (see the roadmap). |
| 551 primitives, each pointing into a vertex list it **shares** with the other primitives of its mesh, one per material. They reference 123,953 vertex slots, but only 44,247 distinct vertices per primitive. | Copy only the vertices each primitive uses. |
| Indices are 32-bit, but no baked model has more than 1,228 vertices. | 16-bit indices, counted from the model's first vertex. |
| Every model's root node sits at (2, 0, 1.5). A terrain tile spans −0.5 to 0.5: one unit is one tile. | Drop the root's translation: the scene places models. |
| Every file lists its model node as the scene root, but that node is also the child of an unused `tmpParent` node. | Repair it before parsing (§7.3). |
| `turret_single` is three levels deep; its barrels are rotated −90° about x. | The fixture that proves parent order and rotations survive. |

This is Fabian's *domain knowledge* (§2.4.6): facts about this data that let the code store and do less. If you later add a kit that breaks one of these facts, a test will tell you which one, because each decision below has one.

## 2. Move the kit into the repository

`GLTF format` has a space in its name, and the build passes paths through command lines it assembles from strings. Move the files somewhere plain, and keep the license next to them. From the repository root, in PowerShell:

```powershell
New-Item -ItemType Directory -Force assets\space_kit | Out-Null
Move-Item "GLTF format\*.glb" assets\space_kit\
Remove-Item "GLTF format"
Copy-Item "$env:USERPROFILE\Downloads\kenney_space-kit\License.txt" assets\space_kit\
```

Then write the manifest, one model name per line, without `.glb`:

```powershell
(Get-ChildItem assets\space_kit\*.glb).BaseName | Set-Content assets\space_kit\models.txt
(Get-Content assets\space_kit\models.txt).Count
```

Expect `153`. The last line is `weapon_rifle`.

The platform layer can't list a directory, and it doesn't need to. **The manifest is the model table's key**: line N is model N, so a model's number changes only when you edit the manifest, never because a file appeared. Later, game data can refer to model numbers, and you can trim the manifest to the models the game uses.

## 3. Vendor cgltf

A `.glb` file is a 12-byte header, a JSON chunk, and a binary chunk. The binary part is easy; the JSON is a general glTF document. [cgltf](https://github.com/jkuhlmann/cgltf) is a single C99 header that parses it. It's MIT licensed, and the license is in the file itself. Pin a release, so the code below and your copy agree:

```powershell
New-Item -ItemType Directory -Force third_party\cgltf | Out-Null
Invoke-WebRequest https://raw.githubusercontent.com/jkuhlmann/cgltf/v1.15/cgltf.h -OutFile third_party\cgltf\cgltf.h
Select-String -Path third_party\cgltf\cgltf.h -Pattern "Version: 1.15"
```

The last command prints one line with `Version: 1.15`.

A single-header library has two halves. Every file that includes it gets the declarations; exactly one file defines `CGLTF_IMPLEMENTATION` first and gets the function bodies. Give that file its own name, so it's obvious where the bodies live:

```c file:memory/cgltf_impl.c
/* The one place cgltf's function bodies are compiled. */
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996) /* cgltf calls strcpy and strncpy */
#endif
#define CGLTF_IMPLEMENTATION
#include "../third_party/cgltf/cgltf.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
```

Two details:

- **The relative include.** `"../third_party/cgltf/cgltf.h"` is found from `memory/`, so neither the test command nor the builder's command needs a new `/I` flag.
- **The pragma, not `_CRT_SECURE_NO_WARNINGS`.** MSVC's `/W4` warns (C4996) at every `strcpy` in cgltf. Defining `_CRT_SECURE_NO_WARNINGS` would work in the test program, where this file is its own translation unit. In `build.exe`, though, `build.c` includes `.c` files directly (Lesson 04's unity build), and `<stdio.h>` is already included long before this file. The macro would come too late. The pragma works in both.

**Only the baker includes cgltf.** The engine and the host read the pack, never glTF.

## 4. Design the tables

### 4.1 From a node tree to tables

glTF stores a model as a tree: nodes with children, nodes pointing at meshes, meshes holding primitives, primitives pointing at accessors and materials. The usual C translation is a struct per concept with pointers between them. Fabian's chapter 2 does the opposite: it takes a level file full of objects and normalizes it into tables, one fact per row, no arrays in a cell, no NULLs (first normal form, §2.4.2). Apply the same steps to a model:

```text
Model        first_part  part_count  first_vertex  vertex_count       one row per model
ModelName    text[32]                                                 same row number; cold
Part         parent  translation  rotation  scale                     one row per node
PartMesh     part  first_index  index_count                           only parts with geometry
Vertex       position  normal  color                                  interleaved
index        uint16_t, counted from the model's first_vertex
Color        rgba[4]                                                  11 rows for this kit
```

Each row type answers one question, and each decision comes from §1:

- **A model is a range of parts and a range of vertices.** No pointers: a row number into another table is the reference. Ranges work because the bake appends a model's rows together.
- **Names are their own table.** The renderer and the simulation never read a name, and a name is twice the size of the model row. Keeping it apart means a loop over models never pulls names into cache. Fabian calls this splitting hot data from cold data (§2.4, and §8.4 on tables).
- **A part's parent comes before it, and a root is its own parent.** The order lets one forward pass compute every part's world transform: by the time you reach a part, its parent is done. A root that is its own parent means `parent` is never a "no parent" value, so that pass has nothing to check.
- **Only parts with geometry get a `PartMesh` row.** The astronaut's root has no mesh. Instead of a part with a null mesh, which every reader must check, there's simply no row. This is §2.4.2's first normal form: an optional column becomes its own table.
- **The vertex is interleaved, not split into columns.** Data-oriented doesn't mean every table is a struct of arrays. It means the layout follows the reads. The GPU reads a vertex's position, normal, and color together, every time. Scene state, where different systems read different columns, is where Lesson 27 splits columns apart.
- **A color is a row in the palette.** 11 colors, one byte per vertex. Changing a palette row repaints every vertex that uses it, which is how team colors will work: `metalRed` is the accent color on the vehicles.

The baked tables are row structs because every reader reads whole rows. Fixed-size arrays from an arena hold them, sized by an `AssetLimits` you choose; the kit needs 153, 195, 192, 44,247, 84,045, and 11 rows.

### 4.2 The header

Create the header. It declares everything this lesson builds, including the pack format of §9:

```c file:memory/asset_pack.h
#ifndef ASSET_PACK_H
#define ASSET_PACK_H

#include <stdint.h>
#include <stdbool.h>
#include "arena.h"
#include "../buffer.h"
#include "../error.h"
#include "../platform.h"

/* One row per model, in manifest order: line N of models.txt is model N. */
typedef struct Model {
    uint32_t first_part;    /* parts[first_part] is the model's root */
    uint32_t part_count;
    uint32_t first_vertex;  /* the model's index values count from this vertex */
    uint32_t vertex_count;
} Model;

/* Cold: read only to look a model up by name. Same row number as its Model. */
typedef struct ModelName {
    char text[32];          /* NUL-terminated file name without .glb */
} ModelName;

/* One row per glTF node. A parent comes before its children; a root is its own parent. */
typedef struct Part {
    uint32_t parent;        /* row in the parts table */
    float translation[3];
    float rotation[4];      /* unit quaternion: x, y, z, w */
    float scale[3];
} Part;

/* Only parts with geometry have a row. */
typedef struct PartMesh {
    uint32_t part;          /* row in the parts table */
    uint32_t first_index;   /* row in the index table */
    uint32_t index_count;
} PartMesh;

/* Interleaved: the GPU reads all of one vertex at once. */
typedef struct Vertex {
    float position[3];
    float normal[3];
    uint8_t color;          /* row in the palette */
    uint8_t unused[3];
} Vertex;

typedef struct Color {
    uint8_t rgba[4];
} Color;

/* How many rows each table can hold. */
typedef struct AssetLimits {
    uint32_t models;
    uint32_t parts;
    uint32_t meshes;
    uint32_t vertices;
    uint32_t indices;
    uint32_t colors;
} AssetLimits;

typedef struct AssetTables {
    AssetLimits limits;
    uint32_t model_count;
    uint32_t part_count;
    uint32_t mesh_count;
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t color_count;
    Model *models;
    ModelName *model_names;
    Part *parts;
    PartMesh *meshes;
    Vertex *vertices;
    uint16_t *indices;      /* relative to the model's first_vertex */
    Color *palette;
} AssetTables;

/* Takes every table from arena, all or nothing. Every count starts at 0. */
bool asset_tables_init(AssetTables *tables, Arena *arena, AssetLimits limits, Error *err);

/* Reads the whole file into capacity bytes from arena, 16-byte aligned. Fails if it fills them. */
bool read_asset_file(PathView path, Arena *arena, size_t capacity, ByteView *out, Error *err);

/* Row of the model called name, by exact match. */
bool asset_find_model(const AssetTables *tables, PathView name, uint32_t *row);

#define ASSET_PACK_MAGIC 0x4B415053u  /* "SPAK" in a little-endian file */
#define ASSET_PACK_VERSION 1u

/* Where one table's rows are in the file. */
typedef struct AssetPackTable {
    uint32_t offset;        /* from the start of the file, multiple of 16 */
    uint32_t count;
    uint32_t row_size;      /* sizeof the row struct when the pack was written */
} AssetPackTable;

enum {
    PACK_MODELS,
    PACK_MODEL_NAMES,
    PACK_PARTS,
    PACK_MESHES,
    PACK_VERTICES,
    PACK_INDICES,
    PACK_PALETTE,
    PACK_TABLE_COUNT
};

typedef struct AssetPackHeader {
    uint32_t magic;
    uint32_t version;
    AssetPackTable tables[PACK_TABLE_COUNT];
} AssetPackHeader;

/* Writes the header and every table's rows to path. */
bool asset_pack_write(const AssetTables *tables, PathView path, Error *err);

/* Reads the pack into capacity bytes from arena; the tables point into those bytes. */
bool asset_pack_read(PathView path, Arena *arena, size_t capacity, AssetTables *out, Error *err);

#endif
```

`#include "../platform.h"` follows your `platform_test.c`: the root headers are one directory up from `memory/`. `Vertex` is 28 bytes: 24 for the floats, one for the color, and three unused bytes to keep the next vertex's floats 4-byte aligned. `Part` is 44.

And the baker's header:

```c file:memory/asset_bake.h
#ifndef ASSET_BAKE_H
#define ASSET_BAKE_H

#include "asset_pack.h"

/* Appends one .glb as model row tables->model_count, all or nothing.
   scratch is used only while it runs: it ends where it started. */
bool asset_bake_glb(AssetTables *tables, PathView name, ByteView glb, Arena *scratch, Error *err);

/* Makes a Kenney model node a real glTF root, in place. False if bytes has no tmpParent link. */
bool asset_repair_kenney_root(unsigned char *bytes, size_t length);

/* Bakes every model listed in the manifest (one name per line, no .glb) from directory. */
bool asset_bake_manifest(AssetTables *tables, PathView directory, ByteView manifest, Arena *scratch, Error *err);

#endif
```

### 4.3 Stub everything and add the files to the build

Create `memory/asset_pack.c` and `memory/asset_bake.c` with a stub for every function above. Each stub casts its parameters to `(void)`, and the `bool` ones set `"<name>: not implemented"` and return `false`. `asset_repair_kenney_root` and `asset_find_model` have no `Error`: return `false`.

```c file:memory/asset_pack.c
#include "asset_pack.h"

#include <string.h>

bool asset_tables_init(AssetTables *tables, Arena *arena, AssetLimits limits, Error *err)
{
    (void)tables;
    (void)arena;
    (void)limits;
    SET_ERROR(err, "asset_tables_init: not implemented");
    return false;
}

// ... the same for read_asset_file, asset_find_model, asset_pack_write, asset_pack_read ...
```

`asset_bake.c` starts with `#include "asset_bake.h"`, `#include <string.h>`, and `#include "../third_party/cgltf/cgltf.h"`, then its three stubs.

Create the test file with its fixtures:

```c file:memory_test/asset_test.c
#include <string.h>
#include "utest.h"
#include "test_arena.h"
#include "asset_bake.h"

#define KIT_DIR "assets/space_kit"
#define ASSET_TEST_DIR "out/asset_test"

/* Room for the whole kit with some to spare. */
static const AssetLimits kit_limits = {
    .models = 256, .parts = 512, .meshes = 512, .vertices = 65536, .indices = 131072, .colors = 256,
};

/* Tables from arena, and the named model baked into them. */
static bool BakeOne(Arena *arena, AssetTables *tables, PathView name, PathView path, Error *err)
{
    ByteView glb = {0};
    return asset_tables_init(tables, arena, kit_limits, err)
        && read_asset_file(path, arena, 1u << 20, &glb, err)
        && asset_bake_glb(tables, name, glb, arena, err);
}
```

The tests read the real kit from `assets/space_kit`. That's relative to the repository root, where `devenv` runs the test program. Writes go under `out/asset_test/`, which `devenv` doesn't watch.

Add the new files to the test program's source list, before the platform file: `memory_test/asset_test.c`, `memory/asset_pack.c`, `memory/asset_bake.c`, and `memory/cgltf_impl.c`. That's `TEST_SOURCES` since Lesson 04, or the `COMPILE_TESTS` string if your `build.c` still has it. No new flags: `/I memory` already finds the headers.

> [!success] Green
> Save. Everything compiles, and every earlier test still passes. With no `UTEST` in `asset_test.c` yet, there is nothing new to run.

## 5. `asset_tables_init`

The tables come from an arena, like everything else, and all seven come together or not at all.

```c file:memory_test/asset_test.c
// ... existing BakeOne ...

UTEST(AssetTables, InitTakesEveryTableFromTheArena)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables tables;
    AssetLimits limits = { .models = 1, .parts = 2, .meshes = 3, .vertices = 4, .indices = 5, .colors = 6 };
    ASSERT_TRUE_MSG(asset_tables_init(&tables, arena, limits, &err), err.message);
    EXPECT_EQ(0u, tables.model_count);
    EXPECT_EQ(0u, tables.color_count);
    EXPECT_EQ(4u, tables.limits.vertices);
    EXPECT_TRUE(tables.vertices != NULL);
    EXPECT_TRUE(arena->used >= 4 * sizeof(Vertex));
}

UTEST(AssetTables, RefusesLimitsTheArenaCannotHold)
{
    unsigned char storage[256];
    Arena arena;
    arena_init(&arena, storage, sizeof(storage));
    Error err = {0};
    AssetTables tables = {0};
    /* Every table fits in 256 bytes except the 28,000-byte vertex table. */
    AssetLimits limits = { .models = 1, .parts = 1, .meshes = 1, .vertices = 1000, .indices = 1, .colors = 1 };
    EXPECT_FALSE(asset_tables_init(&tables, &arena, limits, &err));
    EXPECT_EQ((size_t)0, arena.used);
    EXPECT_TRUE(strstr(err.message, "256 bytes left") != NULL);
}
```

> [!failure] Red
> `out\memory_test.exe --filter=AssetTables.*`: the first test stops at its `ASSERT` with `Message : asset_tables_init: not implemented`. The second fails only at its last check, the `strstr`: the stub returns `false` and takes nothing, so the first two pass, but its message doesn't say how many bytes were left. Its other job is to fail when the real version leaks. Its limits are chosen so that some tables fit and one doesn't, which is the case a leak needs.

Take each table, check them all at once, and on any failure rewind the arena to where it was:

```c file:memory/asset_pack.c
bool asset_tables_init(AssetTables *tables, Arena *arena, AssetLimits limits, Error *err)
{
    const size_t mark = arena->used;
    AssetTables t = { .limits = limits };
    t.models = arena_alloc(arena, limits.models * sizeof(Model), 16);
    t.model_names = arena_alloc(arena, limits.models * sizeof(ModelName), 16);
    t.parts = arena_alloc(arena, limits.parts * sizeof(Part), 16);
    t.meshes = arena_alloc(arena, limits.meshes * sizeof(PartMesh), 16);
    t.vertices = arena_alloc(arena, limits.vertices * sizeof(Vertex), 16);
    t.indices = arena_alloc(arena, limits.indices * sizeof(uint16_t), 16);
    t.palette = arena_alloc(arena, limits.colors * sizeof(Color), 16);
    if (t.models == NULL || t.model_names == NULL || t.parts == NULL || t.meshes == NULL
        || t.vertices == NULL || t.indices == NULL || t.palette == NULL) {
        arena->used = mark;
        SET_ERROR(err, "asset_tables_init: the arena has %zu bytes left, not enough for these limits",
                  arena->capacity - mark);
        return false;
    }
    *tables = t;
    return true;
}
```

> [!success] Green
> Both `AssetTables` tests pass.

Calling `arena_alloc` seven times and checking once is safe: a failed `arena_alloc` returns `NULL` and leaves the cursor alone (Lesson 02), so later calls still try, and the rewind undoes the ones that succeeded. **Mutation check:** delete `arena->used = mark;`. `RefusesLimitsTheArenaCannotHold` goes red with `Actual : 0 vs 132`: the six small tables fit, the vertex table doesn't, and without the rewind the small ones stay taken. Restore it.

With `kit_limits`, the tables take 2,139,136 bytes of arena. Most of that is the 65,536 × 28 bytes of vertex table.

## 6. `read_asset_file`

This is [Lesson 13 §6.2](13-c-codegen-tutorial.md)'s `read_schema` for binary files: read until `read_file` returns nothing, refuse a file that fills the buffer (it may be longer), and give the buffer back on any failure. If you've done Lesson 13, compare the two: only the types differ. Here it uses Lesson 01's `ByteBuffer`/`ByteView` signature, and 16-byte alignment, so the pack of §9 can point into the buffer directly.

```c file:memory_test/asset_test.c
// ... existing AssetTables tests ...

UTEST(ReadAssetFile, ReadsTheWholeFile)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    ByteView glb = {0};
    ASSERT_TRUE_MSG(read_asset_file(PATH_VIEW(KIT_DIR "/terrain.glb"), arena, 1u << 20, &glb, &err), err.message);
    EXPECT_EQ((size_t)1556, glb.length);
    EXPECT_EQ(0, memcmp(glb.data, "glTF", 4));
}

UTEST(ReadAssetFile, RefusesAFileThatFillsTheBuffer)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    ByteView glb = {0};
    EXPECT_FALSE(read_asset_file(PATH_VIEW(KIT_DIR "/terrain.glb"), arena, 1556, &glb, &err));
    EXPECT_EQ((size_t)0, arena->used);
}
```

`terrain.glb` is 1,556 bytes. Every `.glb` starts with the 4 bytes `glTF`.

> [!failure] Red
> `ReadsTheWholeFile`: `Message : read_asset_file: not implemented`. If it says `open_file` failed instead, the test program isn't running from the repository root, or §2's move didn't happen.

```c file:memory/asset_pack.c
bool read_asset_file(PathView path, Arena *arena, size_t capacity, ByteView *out, Error *err)
{
    PlatformFile file = {0};
    if (!open_file(path, &file, err)) {
        return false;
    }
    const size_t mark = arena->used;
    unsigned char *buffer = arena_alloc(arena, capacity, 16);
    bool ok = buffer != NULL;
    if (!ok) {
        SET_ERROR(err, "read_asset_file: no room for %zu bytes", capacity);
    }
    size_t total = 0;
    /* read_file promises "up to" what fits; zero means end of file. */
    while (ok && total < capacity) {
        ByteView got = {0};
        ByteBuffer rest = { .data = buffer + total, .capacity = capacity - total };
        if (!read_file(&file, rest, &got, err)) {
            ok = false;
        } else if (got.length == 0) {
            break;
        } else {
            total += got.length;
        }
    }
    if (ok && total == capacity) {
        SET_ERROR(err, "read_asset_file: %.*s does not fit in %zu bytes", (int)path.length, path.data, capacity);
        ok = false;
    }
    Error close_err = {0};
    if (!close_file(&file, &close_err) && ok) {
        *err = close_err;
        ok = false;
    }
    if (!ok) {
        arena->used = mark;
        return false;
    }
    *out = (ByteView){ .data = buffer, .length = total };
    return true;
}
```

> [!success] Green
> Both `ReadAssetFile` tests pass. With a capacity of exactly 1,556 the buffer fills, so the file might be longer, and the call refuses it.

## 7. Bake one model

### 7.1 A tile: one model, one part

`terrain.glb` is the smallest model in the kit: one node, one mesh, one primitive, 4 vertices, 2 triangles, and the `rock` color. Start there.

```c file:memory_test/asset_test.c
// ... existing ReadAssetFile tests ...

UTEST(AssetBake, TerrainIsOneModelWithOnePart)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ASSERT_TRUE_MSG(BakeOne(arena, &t, PATH_VIEW("terrain"), PATH_VIEW(KIT_DIR "/terrain.glb"), &err), err.message);
    ASSERT_EQ(1u, t.model_count);
    EXPECT_EQ(1u, t.part_count);
    EXPECT_EQ(1u, t.mesh_count);
    EXPECT_EQ(4u, t.vertex_count);
    EXPECT_EQ(6u, t.index_count);
    EXPECT_EQ(1u, t.color_count);
    EXPECT_EQ(0u, t.models[0].first_part);
    EXPECT_EQ(1u, t.models[0].part_count);
    EXPECT_EQ(4u, t.models[0].vertex_count);
    EXPECT_STREQ("terrain", t.model_names[0].text);
}
```

> [!failure] Red
> `Message : asset_bake_glb: not implemented`.

### 7.2 Parse, walk the nodes, copy the primitives

This is the first real version of the baker. Replace the whole of `asset_bake.c`, keeping the stubs for `asset_repair_kenney_root` and `asset_bake_manifest` at the end:

```c file:memory/asset_bake.c
#include "asset_bake.h"

#include <string.h>
#include "../third_party/cgltf/cgltf.h"

/* cgltf allocates through these, so a parse lives in the scratch arena. */
static void *bake_alloc(void *user, cgltf_size size)
{
    return arena_alloc((Arena *)user, size, 16);
}

/* Nothing to do: the whole parse goes away when the arena rewinds. */
static void bake_free(void *user, void *ptr)
{
    (void)user;
    (void)ptr;
}

/* Row of rgba in the palette, added if it's new. False if the palette is full. */
static bool palette_row(AssetTables *t, const uint8_t rgba[4], uint8_t *row)
{
    for (uint32_t i = 0; i < t->color_count; i++) {
        if (memcmp(t->palette[i].rgba, rgba, 4) == 0) {
            *row = (uint8_t)i;
            return true;
        }
    }
    if (t->color_count == t->limits.colors) {
        return false;
    }
    memcpy(t->palette[t->color_count].rgba, rgba, 4);
    *row = (uint8_t)t->color_count;
    t->color_count++;
    return true;
}

/* 0.0-1.0 to 0-255, rounded to nearest. */
static uint8_t unit_to_byte(float x)
{
    if (x <= 0.0f) {
        return 0;
    }
    if (x >= 1.0f) {
        return 255;
    }
    return (uint8_t)((x * 255.0f) + 0.5f);
}

/* Appends the primitive's triangles to the model whose vertices start at first_vertex. */
static bool bake_primitive(AssetTables *t, const cgltf_primitive *primitive, uint32_t first_vertex,
                           Arena *scratch, Error *err)
{
    const cgltf_accessor *position = NULL;
    const cgltf_accessor *normal = NULL;
    for (cgltf_size i = 0; i < primitive->attributes_count; i++) {
        if (primitive->attributes[i].type == cgltf_attribute_type_position) {
            position = primitive->attributes[i].data;
        } else if (primitive->attributes[i].type == cgltf_attribute_type_normal) {
            normal = primitive->attributes[i].data;
        }
    }
    if (primitive->type != cgltf_primitive_type_triangles || primitive->indices == NULL
        || position == NULL || normal == NULL || normal->count != position->count) {
        SET_ERROR(err, "asset_bake_glb: a primitive is not indexed triangles with positions and normals");
        return false;
    }

    uint8_t rgba[4] = { 255, 255, 255, 255 };
    if (primitive->material != NULL) {
        const cgltf_float *factor = primitive->material->pbr_metallic_roughness.base_color_factor;
        for (int c = 0; c < 4; c++) {
            rgba[c] = unit_to_byte(factor[c]);
        }
    }
    uint8_t color = 0;
    if (!palette_row(t, rgba, &color)) {
        SET_ERROR(err, "asset_bake_glb: the palette is full at %u colors", t->limits.colors);
        return false;
    }

    (void)scratch;
    /* The whole vertex list, whether or not this primitive uses all of it. */
    const uint32_t base = t->vertex_count - first_vertex;
    if ((base + position->count) > 65536) {
        SET_ERROR(err, "asset_bake_glb: more than 65536 vertices in one model");
        return false;
    }
    if ((t->vertex_count + position->count) > t->limits.vertices) {
        SET_ERROR(err, "asset_bake_glb: the vertex table is full at %u rows", t->limits.vertices);
        return false;
    }
    for (cgltf_size v = 0; v < position->count; v++) {
        Vertex *out = &t->vertices[t->vertex_count];
        *out = (Vertex){ .color = color };
        cgltf_accessor_read_float(position, v, out->position, 3);
        cgltf_accessor_read_float(normal, v, out->normal, 3);
        t->vertex_count++;
    }
    for (cgltf_size i = 0; i < primitive->indices->count; i++) {
        cgltf_size source = cgltf_accessor_read_index(primitive->indices, i);
        if (source >= position->count) {
            SET_ERROR(err, "asset_bake_glb: index %zu is past %zu vertices", (size_t)source, (size_t)position->count);
            return false;
        }
        if (t->index_count == t->limits.indices) {
            SET_ERROR(err, "asset_bake_glb: the index table is full at %u rows", t->limits.indices);
            return false;
        }
        t->indices[t->index_count] = (uint16_t)(base + source);
        t->index_count++;
    }
    return true;
}

/* Appends one part row for node, and a mesh row if it has geometry. */
static bool bake_part(AssetTables *t, const cgltf_node *node, uint32_t parent, bool is_root,
                      uint32_t first_vertex, Arena *scratch, Error *err)
{
    (void)is_root;
    if (node->has_matrix) {
        SET_ERROR(err, "asset_bake_glb: node %s has a matrix, not translation, rotation, and scale",
                  node->name ? node->name : "(unnamed)");
        return false;
    }
    if (t->part_count == t->limits.parts) {
        SET_ERROR(err, "asset_bake_glb: the part table is full at %u rows", t->limits.parts);
        return false;
    }
    const uint32_t row = t->part_count;
    Part *part = &t->parts[row];
    *part = (Part){ .parent = parent, .rotation = { 0, 0, 0, 1 }, .scale = { 1, 1, 1 } };
    if (node->has_translation) {
        memcpy(part->translation, node->translation, sizeof(part->translation));
    }
    if (node->has_rotation) {
        memcpy(part->rotation, node->rotation, sizeof(part->rotation));
    }
    if (node->has_scale) {
        memcpy(part->scale, node->scale, sizeof(part->scale));
    }
    t->part_count++;

    if (node->mesh == NULL) {
        return true;
    }
    if (t->mesh_count == t->limits.meshes) {
        SET_ERROR(err, "asset_bake_glb: the mesh table is full at %u rows", t->limits.meshes);
        return false;
    }
    const uint32_t first_index = t->index_count;
    for (cgltf_size i = 0; i < node->mesh->primitives_count; i++) {
        if (!bake_primitive(t, &node->mesh->primitives[i], first_vertex, scratch, err)) {
            return false;
        }
    }
    t->meshes[t->mesh_count] = (PartMesh){ .part = row, .first_index = first_index,
                                           .index_count = t->index_count - first_index };
    t->mesh_count++;
    return true;
}

/* Parses glb into data, with every allocation in scratch. */
static bool parse_glb(ByteView glb, Arena *scratch, cgltf_data **data, Error *err)
{
    cgltf_options options = {0};
    options.type = cgltf_file_type_glb;
    options.memory.alloc_func = bake_alloc;
    options.memory.free_func = bake_free;
    options.memory.user_data = scratch;
    cgltf_result result = cgltf_parse(&options, glb.data, glb.length, data);
    if (result == cgltf_result_success) {
        /* For a .glb this only points buffer 0 at the binary chunk; it opens no file. */
        result = cgltf_load_buffers(&options, *data, NULL);
    }
    if (result == cgltf_result_success) {
        result = cgltf_validate(*data);
    }
    if (result != cgltf_result_success) {
        SET_ERROR(err, "asset_bake_glb: cgltf result %d", (int)result);
        return false;
    }
    return true;
}

/* Appends the model's parts breadth-first, so every parent comes before its children. */
static bool bake_nodes(AssetTables *t, const cgltf_data *data, Arena *scratch, Error *err)
{
    const cgltf_scene *scene = data->scene ? data->scene : data->scenes;
    if (scene == NULL || scene->nodes_count != 1) {
        SET_ERROR(err, "asset_bake_glb: expected a scene with exactly one root node");
        return false;
    }
    const cgltf_node **queue = arena_alloc(scratch, data->nodes_count * sizeof(*queue), 16);
    uint32_t *parents = arena_alloc(scratch, data->nodes_count * sizeof(*parents), 16);
    if (queue == NULL || parents == NULL) {
        SET_ERROR(err, "asset_bake_glb: no scratch room for %zu nodes", (size_t)data->nodes_count);
        return false;
    }
    const uint32_t first_part = t->part_count;
    const uint32_t first_vertex = t->vertex_count;
    size_t head = 0;
    size_t tail = 0;
    queue[tail] = scene->nodes[0];
    parents[tail] = first_part;  /* the root is its own parent */
    tail++;
    while (head < tail) {
        const cgltf_node *node = queue[head];
        const uint32_t row = t->part_count;
        if (!bake_part(t, node, parents[head], head == 0, first_vertex, scratch, err)) {
            return false;
        }
        head++;
        for (cgltf_size c = 0; c < node->children_count; c++) {
            if (tail == data->nodes_count) {
                SET_ERROR(err, "asset_bake_glb: the node tree has a cycle");
                return false;
            }
            queue[tail] = node->children[c];
            parents[tail] = row;
            tail++;
        }
    }
    return true;
}

bool asset_bake_glb(AssetTables *tables, PathView name, ByteView glb, Arena *scratch, Error *err)
{
    if (name.length >= sizeof(tables->model_names[0].text)) {
        SET_ERROR(err, "asset_bake_glb: the name %.*s is longer than %zu bytes", (int)name.length, name.data,
                  sizeof(tables->model_names[0].text) - 1);
        return false;
    }
    if (tables->model_count == tables->limits.models) {
        SET_ERROR(err, "asset_bake_glb: the model table is full at %u rows", tables->limits.models);
        return false;
    }
    const uint32_t first_part = tables->part_count;
    const uint32_t first_vertex = tables->vertex_count;
    const size_t mark = scratch->used;

    cgltf_data *data = NULL;
    bool ok = parse_glb(glb, scratch, &data, err) && bake_nodes(tables, data, scratch, err);
    scratch->used = mark;
    if (!ok) {
        return false;
    }

    const uint32_t row = tables->model_count;
    tables->models[row] = (Model){
        .first_part = first_part,
        .part_count = tables->part_count - first_part,
        .first_vertex = first_vertex,
        .vertex_count = tables->vertex_count - first_vertex,
    };
    ModelName *model_name = &tables->model_names[row];
    memset(model_name->text, 0, sizeof(model_name->text));
    memcpy(model_name->text, name.data, name.length);
    tables->model_count++;
    return true;
}

// ... existing stubs for asset_repair_kenney_root and asset_bake_manifest ...
```

Here's what each piece does:

- **cgltf allocates from `scratch`.** `cgltf_options.memory` takes an allocation function and a free function. Pointing them at the arena means a parse uses no `malloc`, and `scratch->used = mark` after the bake frees the whole parse in one assignment. `bake_free` does nothing, which is what freeing one allocation means in an arena.
- **`cgltf_parse`, `cgltf_load_buffers`, `cgltf_validate`.** The parse reads the JSON and finds the binary chunk. For a `.glb` with no external files, `cgltf_load_buffers` only points buffer 0 at that chunk; it never opens a file, so the `NULL` path is fine. `cgltf_validate` checks, among other things, that every accessor fits in its buffer view and every buffer view fits in its buffer. After that, reading an accessor can't run off the end of the file. It doesn't check that index values are in range, which is why `bake_primitive` checks `source` itself.
- **The walk is breadth-first.** A queue in scratch holds nodes not yet baked, with the part row of each node's parent. A node's row is assigned when it leaves the queue, and its children join the queue after it, so a parent always gets a lower row than its children. The root's parent is its own row.
- **`cgltf_accessor_read_float` and `cgltf_accessor_read_index`** read one element whatever its stored type, stride, or normalization. They're slow next to a raw copy, but the bake runs once per build, not per frame.
- **Indices are model-relative.** `base + source` counts from the model's `first_vertex`, which keeps them in 16 bits. The renderer adds `first_vertex` back with a base-vertex draw or a vertex-buffer offset.
- **This version copies a primitive's whole vertex list**, used or not. §7.5 will show what that costs.

> [!failure] Red
> `Message : asset_bake_glb: cgltf result 4`.

### 7.3 Every file in the kit breaks a glTF rule

`4` is `cgltf_result_invalid_gltf`. cgltf rejects the file while parsing, before it builds anything. Look at the JSON that every Space Kit file starts with (whitespace added):

```json
"nodes": [
  { "children": [1], "name": "tmpParent", "translation": [0,0,0], ... },
  { "name": "terrain", "translation": [2,0,1.5], ..., "mesh": 0 }
],
"scenes": [ { "nodes": [1] } ],
"scene": 0
```

The scene's root is node 1, the model. But node 1 is also the child of node 0, `tmpParent`, which no scene uses. The [glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#scenes) requires that the nodes a scene lists be root nodes, with no parent. cgltf enforces it in its pointer fixup, and has in every release I checked (1.10, 1.13, 1.15). All 153 files have exactly the same 34 bytes: `{"children":[1],"name":"tmpParent"`. It's an exporter quirk (the files say `"generator":"UniGLTF-1.27"`).

You can't fix cgltf, and editing the downloaded files means you'd have to fix them again on every download. Instead, repair a copy in scratch before parsing. Overwrite `"children":[1],` with 15 spaces. JSON allows whitespace between tokens, so the result is valid. The file stays the same length, so every offset in the GLB header and binary chunk stays right. And `tmpParent` becomes a lone node nothing uses, which is allowed.

Test the repair on its own first, with a string that also has a second, legitimate `"children":[1]` that must survive:

```c file:memory_test/asset_test.c
// ... existing ReadAssetFile tests ...

UTEST(AssetBake, RepairBlanksOnlyTheTmpParentLink)
{
    char json[] = "[{\"children\":[1],\"name\":\"tmpParent\"},{\"children\":[1],\"name\":\"body\"}]";
    EXPECT_TRUE(asset_repair_kenney_root((unsigned char *)json, sizeof(json) - 1));
    EXPECT_STREQ("[{               \"name\":\"tmpParent\"},{\"children\":[1],\"name\":\"body\"}]", json);
    /* Nothing left to repair the second time. */
    EXPECT_FALSE(asset_repair_kenney_root((unsigned char *)json, sizeof(json) - 1));
}
```

> [!failure] Red
> The stub returns `false`, and the string is unchanged.

Replace the stub. The match includes `"name":"tmpParent"`, so a `"children":[1]` anywhere else is left alone:

```c file:memory/asset_bake.c
/* Every Kenney file lists its model node as the scene's root, but the model node is also the only
   child of an unused node, tmpParent. glTF requires a scene's roots to have no parent, so cgltf refuses
   the file. Blanking the link makes the model node a real root; JSON allows the spaces, and every
   offset in the file stays the same. False if bytes has no such link. */
bool asset_repair_kenney_root(unsigned char *bytes, size_t length)
{
    static const char wrapper[] = "{\"children\":[1],\"name\":\"tmpParent\"";
    static const char link[] = "\"children\":[1],";
    const size_t wrapper_length = sizeof(wrapper) - 1;
    for (size_t i = 0; i + wrapper_length <= length; i++) {
        if (memcmp(bytes + i, wrapper, wrapper_length) == 0) {
            memset(bytes + i + 1, ' ', sizeof(link) - 1);
            return true;
        }
    }
    return false;
}
```

`i + wrapper_length <= length` is the loop condition rather than `i <= length - wrapper_length`, because the subtraction would wrap around for a buffer shorter than the pattern.

Now use it in `asset_bake_glb`. `glb` is a `ByteView`, a read-only borrow of the caller's bytes, so copy it into scratch and repair the copy:

```c file:memory/asset_bake.c
bool asset_bake_glb(AssetTables *tables, PathView name, ByteView glb, Arena *scratch, Error *err)
{
    // ... keep the name and model-table checks, first_part, first_vertex, and mark ...

    if (glb.length < 12) {
        SET_ERROR(err, "asset_bake_glb: %zu bytes is too short for a .glb", glb.length);
        return false;
    }
    /* A copy, so the repair doesn't write into the caller's bytes. */
    unsigned char *copy = arena_alloc(scratch, glb.length, 16);
    if (copy == NULL) {
        SET_ERROR(err, "asset_bake_glb: no scratch room for a %zu-byte copy", glb.length);
        return false;
    }
    memcpy(copy, glb.data, glb.length);
    asset_repair_kenney_root(copy, glb.length);

    cgltf_data *data = NULL;
    ByteView repaired = { .data = copy, .length = glb.length };
    bool ok = parse_glb(repaired, scratch, &data, err) && bake_nodes(tables, data, scratch, err);
    scratch->used = mark;

    // ... keep the rest ...
}
```

The repair's result is ignored on purpose: a file without the quirk is parsed as it is. The `glb.length < 12` check is there because a GLB header is 12 bytes, and `arena_alloc` refuses a size of 0.

> [!success] Green
> `AssetBake.*` passes: `RepairBlanksOnlyTheTmpParentLink` and `TerrainIsOneModelWithOnePart`.

### 7.4 The root sits at the origin

```c file:memory_test/asset_test.c
// ... existing AssetBake tests ...

UTEST(AssetBake, TheRootPartSitsAtTheOrigin)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ASSERT_TRUE_MSG(BakeOne(arena, &t, PATH_VIEW("terrain"), PATH_VIEW(KIT_DIR "/terrain.glb"), &err), err.message);
    ASSERT_EQ(1u, t.part_count);
    EXPECT_EQ(0.0f, t.parts[0].translation[0]);
    EXPECT_EQ(0.0f, t.parts[0].translation[2]);
    EXPECT_EQ(1.0f, t.parts[0].rotation[3]);
    EXPECT_EQ(1.0f, t.parts[0].scale[1]);
    EXPECT_EQ(0u, t.parts[0].parent);
}
```

`EXPECT_EQ` on floats is exact. That's right here: the expected values are copies of exact numbers, not the results of arithmetic.

> [!failure] Red
> `Expected : (0.0f) == (t.parts[0].translation[0])`, `Actual : 0.000000 vs 2.000000`, and `0.000000 vs 1.500000` for z (from a C11 build, Lesson 00 §2; MSVC prints only the file, the line, and `Failure (Expected == Actual)`, once for x and once for z).

Every model in the file is placed at (2, 0, 1.5), as if Kenney's scene had a grid cell there. Where a unit stands is a fact about the scene, not the model. Keep the root's rotation and scale (three models scale their root), and drop only its translation:

```c file:memory/asset_bake.c
static bool bake_part(AssetTables *t, const cgltf_node *node, uint32_t parent, bool is_root,
                      uint32_t first_vertex, Arena *scratch, Error *err)
{
    // ... delete (void)is_root; keep the checks and the row setup ...

    /* Every Kenney model's root sits at (2, 0, 1.5) in its file. The scene places models; the model doesn't. */
    if (node->has_translation && !is_root) {
        memcpy(part->translation, node->translation, sizeof(part->translation));
    }

    // ... keep the rest ...
}
```

> [!success] Green
> `TheRootPartSitsAtTheOrigin` passes.

### 7.5 Primitives share vertex lists

The astronaut is where the kit's layout starts to cost something. Each of its six meshes has three primitives, one per material, and all three point at the same position and normal accessors. Each primitive's indices use about a third of that list.

```c file:memory_test/asset_test.c
// ... existing AssetBake tests ...

UTEST(AssetBake, PrimitivesCopyOnlyTheVerticesTheyUse)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ASSERT_TRUE_MSG(BakeOne(arena, &t, PATH_VIEW("astronautA"), PATH_VIEW(KIT_DIR "/astronautA.glb"), &err),
                    err.message);
    /* 18 primitives point into 6 shared vertex lists of 1,302 vertices in all. */
    EXPECT_EQ(496u, t.vertex_count);
    EXPECT_EQ(888u, t.index_count);
    EXPECT_EQ(7u, t.part_count);
    EXPECT_EQ(6u, t.mesh_count);
    /* The root has no geometry, so the first mesh row is the first arm. */
    EXPECT_EQ(1u, t.meshes[0].part);
    EXPECT_EQ(84u, t.meshes[0].index_count);
}
```

> [!failure] Red
> `Expected : (496u) == (t.vertex_count)`, `Actual : 496 vs 1302`. The other checks already pass.

Copying the whole list per primitive more than doubles the vertices: 1,302 instead of 496. Over the kit, it's 123,953 instead of 44,247. It also gets the colors wrong: a vertex copied for the `metal` primitive gets `metal`'s palette row, even if only the `dark` primitive uses it.

Copy a vertex the first time an index refers to it, and remember where it went. `remap` has one slot per source vertex, filled with `UINT32_MAX` ("not copied yet"), in scratch. It belongs to this primitive only: a vertex used by two primitives with different colors needs two copies, one per color. Replace everything in `bake_primitive` from `(void)scratch;` to the end:

```c file:memory/asset_bake.c
static bool bake_primitive(AssetTables *t, const cgltf_primitive *primitive, uint32_t first_vertex,
                           Arena *scratch, Error *err)
{
    // ... keep the attribute search, the shape check, and the palette lookup ...

    /* remap[source vertex] is its row in this model, or UINT32_MAX until it's copied. */
    uint32_t *remap = arena_alloc(scratch, position->count * sizeof(uint32_t), 16);
    if (remap == NULL) {
        SET_ERROR(err, "asset_bake_glb: no scratch room for %zu vertices", (size_t)position->count);
        return false;
    }
    memset(remap, 0xFF, position->count * sizeof(uint32_t));

    for (cgltf_size i = 0; i < primitive->indices->count; i++) {
        cgltf_size source = cgltf_accessor_read_index(primitive->indices, i);
        if (source >= position->count) {
            SET_ERROR(err, "asset_bake_glb: index %zu is past %zu vertices", (size_t)source, (size_t)position->count);
            return false;
        }
        if (remap[source] == UINT32_MAX) {
            uint32_t local = t->vertex_count - first_vertex;
            if (local > UINT16_MAX) {
                SET_ERROR(err, "asset_bake_glb: more than 65536 vertices in one model");
                return false;
            }
            if (t->vertex_count == t->limits.vertices) {
                SET_ERROR(err, "asset_bake_glb: the vertex table is full at %u rows", t->limits.vertices);
                return false;
            }
            Vertex *v = &t->vertices[t->vertex_count];
            *v = (Vertex){ .color = color };
            cgltf_accessor_read_float(position, source, v->position, 3);
            cgltf_accessor_read_float(normal, source, v->normal, 3);
            remap[source] = local;
            t->vertex_count++;
        }
        if (t->index_count == t->limits.indices) {
            SET_ERROR(err, "asset_bake_glb: the index table is full at %u rows", t->limits.indices);
            return false;
        }
        t->indices[t->index_count] = (uint16_t)remap[source];
        t->index_count++;
    }
    return true;
}
```

`memset` with `0xFF` sets every byte to `0xFF`, which makes every `uint32_t` `0xFFFFFFFF`, `UINT32_MAX`. The remap memory isn't given back per primitive; `asset_bake_glb` rewinds all of scratch at the end. The largest kit file has at most a few thousand vertices per accessor, so that's a few kilobytes.

> [!success] Green
> `PrimitivesCopyOnlyTheVerticesTheyUse` passes.

Now pin the order the remap produces, using the terrain's 4 vertices. Its file indices are `2 1 0 1 2 3`: vertex 2 is met first and becomes row 0, vertex 1 becomes row 1, vertex 0 row 2, and vertex 3 row 3.

```c file:memory_test/asset_test.c
// ... existing AssetBake tests ...

UTEST(AssetBake, TerrainKeepsItsTrianglesAndColor)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ASSERT_TRUE_MSG(BakeOne(arena, &t, PATH_VIEW("terrain"), PATH_VIEW(KIT_DIR "/terrain.glb"), &err), err.message);
    ASSERT_EQ(6u, t.index_count);
    /* The file's indices are 2 1 0 1 2 3; vertex 2 is copied first, so it becomes row 0. */
    const uint16_t expected[6] = { 0, 1, 2, 1, 0, 3 };
    for (int i = 0; i < 6; i++) {
        EXPECT_EQ(expected[i], t.indices[i]);
    }
    EXPECT_EQ(0.5f, t.vertices[0].position[0]);
    EXPECT_EQ(0.5f, t.vertices[0].position[2]);
    EXPECT_EQ(1.0f, t.vertices[0].normal[1]);
    EXPECT_EQ(0, t.vertices[0].color);
    /* rock: base color (0.9098, 0.5176, 0.3882). */
    EXPECT_EQ(232, t.palette[0].rgba[0]);
    EXPECT_EQ(132, t.palette[0].rgba[1]);
    EXPECT_EQ(99, t.palette[0].rgba[2]);
    EXPECT_EQ(255, t.palette[0].rgba[3]);
}
```

It passes at once; it's a guard. The triangles are the same triangles: `(2,1,0)` and `(1,2,3)` in file numbering are `(0,1,2)` and `(1,0,3)` in baked numbering, in the same winding order. **Predict** what a remap that filled rows in source order (0, 1, 2, 3) would make this test print, then check it with a temporary edit.

### 7.6 Parents come before their children

`turret_single` is the kit's deepest model: base → turret → two barrels.

```c file:memory_test/asset_test.c
// ... existing AssetBake tests ...

UTEST(AssetBake, ParentsComeBeforeTheirChildren)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ASSERT_TRUE_MSG(BakeOne(arena, &t, PATH_VIEW("turret_single"), PATH_VIEW(KIT_DIR "/turret_single.glb"), &err),
                    err.message);
    ASSERT_EQ(4u, t.part_count);
    const uint32_t expected[4] = { 0, 0, 1, 1 };
    for (int i = 0; i < 4; i++) {
        EXPECT_EQ(expected[i], t.parts[i].parent);
    }
    /* Each barrel is turned -90 degrees about x. */
    EXPECT_NEAR(-0.7071068f, t.parts[2].rotation[0], 1e-6f);
    EXPECT_NEAR(0.7071068f, t.parts[2].rotation[3], 1e-6f);
}
```

It passes at once: §7.2's breadth-first walk already orders parents first. The row numbers are the parts table's, and this model is the only one baked, so its first part is row 0. **Mutation check:** in `bake_nodes`, change `parents[tail] = row;` to `parents[tail] = first_part;`. The barrels' parents become `0` instead of `1`, and the test fails at `i = 2` and `i = 3`. That's the bug a renderer would show as barrels floating at the base instead of turning with the turret. Restore it.

`EXPECT_NEAR` is for the quaternion, because `0.7071068` is a rounded decimal of a float the file stored in binary.

### 7.7 All or nothing

A model that doesn't fit must not leave half its rows behind. Otherwise the next model's `first_part` would point past a part that belongs to no model.

```c file:memory_test/asset_test.c
// ... existing AssetBake tests ...

UTEST(AssetBake, AFailureLeavesTheTablesAsTheyWere)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    AssetLimits small = kit_limits;
    small.vertices = 100;
    ByteView terrain = {0};
    ByteView astronaut = {0};
    ASSERT_TRUE_MSG(asset_tables_init(&t, arena, small, &err), err.message);
    ASSERT_TRUE_MSG(read_asset_file(PATH_VIEW(KIT_DIR "/terrain.glb"), arena, 1u << 20, &terrain, &err), err.message);
    ASSERT_TRUE_MSG(read_asset_file(PATH_VIEW(KIT_DIR "/astronautA.glb"), arena, 1u << 20, &astronaut, &err),
                    err.message);
    ASSERT_TRUE_MSG(asset_bake_glb(&t, PATH_VIEW("terrain"), terrain, arena, &err), err.message);

    EXPECT_FALSE(asset_bake_glb(&t, PATH_VIEW("astronautA"), astronaut, arena, &err));
    EXPECT_TRUE(strstr(err.message, "vertex table is full") != NULL);
    EXPECT_EQ(1u, t.model_count);
    EXPECT_EQ(1u, t.part_count);
    EXPECT_EQ(4u, t.vertex_count);
    EXPECT_EQ(6u, t.index_count);
    EXPECT_EQ(1u, t.color_count);
}
```

> [!failure] Red
> The astronaut is refused, and `model_count` stays 1, but the other counts don't: `Actual : 1 vs 4` for parts, `4 vs 100` for vertices, `6 vs 162` for indices, and `1 vs 4` for colors. The bake stopped when the 100th vertex filled the table, and the rows before that stayed.

Every count lives in `AssetTables`, so saving the struct saves them all, including the palette's. Restore it on failure. Replace the two locals with one copy:

```c file:memory/asset_bake.c
bool asset_bake_glb(AssetTables *tables, PathView name, ByteView glb, Arena *scratch, Error *err)
{
    // ... keep the name and model-table checks ...

    /* All or nothing: a failure puts back every count and the scratch cursor. */
    const AssetTables before = *tables;
    const size_t mark = scratch->used;

    // ... keep the length check, the copy, the repair, and the parse ...
    scratch->used = mark;
    if (!ok) {
        *tables = before;
        return false;
    }

    const uint32_t row = tables->model_count;
    tables->models[row] = (Model){
        .first_part = before.part_count,
        .part_count = tables->part_count - before.part_count,
        .first_vertex = before.vertex_count,
        .vertex_count = tables->vertex_count - before.vertex_count,
    };
    // ... keep the name copy and model_count++ ...
}
```

The rows the failed bake wrote are still in the arrays, but past the counts, so they're garbage that the next bake overwrites. That's the same rule as an arena's bytes past `used` (Lesson 02).

> [!success] Green
> `AFailureLeavesTheTablesAsTheyWere` passes.

### 7.8 Scratch and names

Two promises from the header remain: scratch ends where it started, and a name must fit `ModelName`.

```c file:memory_test/asset_test.c
// ... existing AssetBake tests ...

UTEST(AssetBake, ScratchEndsWhereItStarted)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ByteView glb = {0};
    ASSERT_TRUE_MSG(asset_tables_init(&t, arena, kit_limits, &err), err.message);
    ASSERT_TRUE_MSG(read_asset_file(PATH_VIEW(KIT_DIR "/terrain.glb"), arena, 1u << 20, &glb, &err), err.message);
    const size_t before = arena->used;
    ASSERT_TRUE_MSG(asset_bake_glb(&t, PATH_VIEW("terrain"), glb, arena, &err), err.message);
    EXPECT_EQ(before, arena->used);
}

UTEST(AssetBake, RefusesANameThatDoesNotFit)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ASSERT_TRUE_MSG(asset_tables_init(&t, arena, kit_limits, &err), err.message);
    /* 32 characters: with its terminator, one byte too many for ModelName. */
    EXPECT_FALSE(asset_bake_glb(&t, PATH_VIEW("a_name_of_exactly_thirty_two_byt"), (ByteView){0}, arena, &err));
    EXPECT_TRUE(strstr(err.message, "longer than 31 bytes") != NULL);
    EXPECT_EQ(0u, t.model_count);
}
```

Both pass at once: §7.2 already rewinds scratch and checks the name. **Mutation check:** change the name check's `>=` to `>`. The 32-character name is accepted, and the empty `glb` is refused instead, for being too short. Without the `strstr` line, the test would still pass, because both refusals leave `model_count` at 0. With it, the test goes red. Restore `>=`.

The longest name in the kit is `terrain_rampLarge_detailed`, 26 characters.

## 8. The whole kit

`asset_bake_manifest` reads the manifest one line at a time, and bakes `directory/name.glb` for each name. It handles `\r\n` (PowerShell writes Windows line endings) and skips empty lines. A failure says which model failed: an error from deep in cgltf is useless if you don't know which of 153 files it came from.

```c file:memory_test/asset_test.c
// ... existing AssetBake tests ...

UTEST(AssetBake, TheWholeKit)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ByteView manifest = {0};
    ASSERT_TRUE_MSG(asset_tables_init(&t, arena, kit_limits, &err), err.message);
    ASSERT_TRUE_MSG(read_asset_file(PATH_VIEW(KIT_DIR "/models.txt"), arena, 64u << 10, &manifest, &err), err.message);
    ASSERT_TRUE_MSG(asset_bake_manifest(&t, PATH_VIEW(KIT_DIR), manifest, arena, &err), err.message);
    EXPECT_EQ(153u, t.model_count);
    EXPECT_EQ(195u, t.part_count);
    EXPECT_EQ(44247u, t.vertex_count);
    EXPECT_EQ(84045u, t.index_count);
    EXPECT_EQ(11u, t.color_count);
    uint32_t row = 0;
    ASSERT_TRUE(asset_find_model(&t, PATH_VIEW("weapon_rifle"), &row));
    EXPECT_EQ(152u, row);
}

UTEST(AssetBake, AManifestFailureNamesTheModel)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables t;
    ASSERT_TRUE_MSG(asset_tables_init(&t, arena, kit_limits, &err), err.message);
    ByteView manifest = BYTE_VIEW("terrain\r\nno_such_model\r\n");
    EXPECT_FALSE(asset_bake_manifest(&t, PATH_VIEW(KIT_DIR), manifest, arena, &err));
    EXPECT_TRUE(strstr(err.message, "no_such_model: ") == err.message);
    /* Models before the failure stay baked. */
    EXPECT_EQ(1u, t.model_count);
}
```

The counts are the survey's numbers from §1. `weapon_rifle` is row 152 because it's the last of 153 manifest lines. If you trimmed the manifest, change the counts to match it: the test's job is to notice when baking the same files produces something different.

> [!failure] Red
> `Message : asset_bake_manifest: not implemented`.

```c file:memory/asset_bake.c
bool asset_bake_manifest(AssetTables *tables, PathView directory, ByteView manifest, Arena *scratch, Error *err)
{
    size_t start = 0;
    while (start < manifest.length) {
        size_t end = start;
        while (end < manifest.length && manifest.data[end] != '\n') {
            end++;
        }
        size_t length = end - start;
        if (length > 0 && manifest.data[start + (length - 1)] == '\r') {
            length--;
        }
        if (length > 0) {
            PathView name = { .data = (const char *)manifest.data + start, .length = length };
            char path_text[260];
            int n = snprintf(path_text, sizeof(path_text), "%.*s/%.*s.glb", (int)directory.length, directory.data,
                             (int)name.length, name.data);
            if (n < 0 || (size_t)n >= sizeof(path_text)) {
                SET_ERROR(err, "asset_bake_manifest: the path for %.*s is too long", (int)name.length, name.data);
                return false;
            }
            PathView path = { .data = path_text, .length = (size_t)n };
            const size_t mark = scratch->used;
            ByteView glb = {0};
            /* 1 MB: the largest Space Kit file is 51 KB. */
            bool ok = read_asset_file(path, scratch, 1u << 20, &glb, err)
                && asset_bake_glb(tables, name, glb, scratch, err);
            scratch->used = mark;
            if (!ok) {
                /* Say which model: a copy, because err is also the output. */
                Error inner = *err;
                SET_ERROR(err, "%.*s: %.200s", (int)name.length, name.data, inner.message);
                return false;
            }
        }
        start = end + 1;
    }
    return true;
}
```

`Error inner = *err;` matters. `SET_ERROR` is `snprintf` into `err->message`, and passing `err->message` as one of its own arguments would make the output overlap an input, which is undefined behavior. `snprintf` needs `<stdio.h>`, which `error.h` includes.

And the lookup, in `asset_pack.c`:

```c file:memory/asset_pack.c
bool asset_find_model(const AssetTables *tables, PathView name, uint32_t *row)
{
    for (uint32_t i = 0; i < tables->model_count; i++) {
        const char *text = tables->model_names[i].text;
        if (strlen(text) == name.length && memcmp(text, name.data, name.length) == 0) {
            *row = i;
            return true;
        }
    }
    return false;
}
```

It's a linear search, on purpose. You look a model up by name once, when you load a scene, not per frame, and 153 rows of 32 bytes is 4.9 KB. Fabian §6 makes the same point: whether a search needs a better structure depends on how often it runs.

> [!success] Green
> Both tests pass. `TheWholeKit` bakes 153 files in about 25 ms in a debug build.

## 9. The pack file

The tables are already in the shape the engine wants, so the file format is the tables themselves: a header saying where each table starts, then each table's rows, as they are in memory. Loading is one read and seven pointer assignments. There's nothing to parse, because the bake did the parsing.

```text
offset 0     AssetPackHeader: magic, version, 7 × { offset, count, row_size }
offset 96    Model rows          153 × 16 bytes
             ModelName rows      153 × 32
             Part rows           195 × 44
             PartMesh rows       192 × 12
             Vertex rows       44247 × 28
             index rows        84045 × 2
             Color rows           11 × 4         every table starts on a multiple of 16
```

The whole kit's pack is 1,425,404 bytes, against 2,014,920 bytes for its 153 `.glb` files: the pack drops the texture coordinates, the node names, and the JSON. Three details make the shortcut safe:

- **`row_size` per table.** If you change `Vertex` and run an old pack, the reader sees 28 bytes in the file and a different `sizeof(Vertex)` in the program, and refuses the pack instead of misreading every vertex. This is the same idea as Lesson 14's layout snapshot, at a much smaller scale: the file describes its own rows.
- **Offsets are multiples of 16, and the file is read into a 16-byte-aligned buffer.** So each table's pointer is correctly aligned for its row type.
- **It's the same machine.** The pack is a build output in `out/`, read by programs built in the same build, so the byte order and padding are those of the compiler that wrote it. It isn't an interchange format. That's what `.glb` is for.

```c file:memory_test/asset_test.c
// ... existing AssetBake tests ...

UTEST(AssetPack, ReadsBackWhatWasWritten)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables baked;
    ASSERT_TRUE_MSG(BakeOne(arena, &baked, PATH_VIEW("turret_single"), PATH_VIEW(KIT_DIR "/turret_single.glb"), &err),
                    err.message);
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(ASSET_TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(asset_pack_write(&baked, PATH_VIEW(ASSET_TEST_DIR "/turret.pak"), &err), err.message);

    AssetTables loaded;
    ASSERT_TRUE_MSG(asset_pack_read(PATH_VIEW(ASSET_TEST_DIR "/turret.pak"), arena, 1u << 20, &loaded, &err),
                    err.message);
    ASSERT_EQ(baked.vertex_count, loaded.vertex_count);
    ASSERT_EQ(baked.index_count, loaded.index_count);
    EXPECT_EQ(1u, loaded.model_count);
    EXPECT_STREQ("turret_single", loaded.model_names[0].text);
    EXPECT_EQ(0, memcmp(baked.parts, loaded.parts, baked.part_count * sizeof(Part)));
    EXPECT_EQ(0, memcmp(baked.vertices, loaded.vertices, baked.vertex_count * sizeof(Vertex)));
    EXPECT_EQ(0, memcmp(baked.indices, loaded.indices, baked.index_count * sizeof(uint16_t)));
}

UTEST(AssetPack, RefusesARowSizeItWasNotBuiltWith)
{
    Arena *arena = test_arena_reset();
    Error err = {0};
    AssetTables baked;
    ASSERT_TRUE_MSG(BakeOne(arena, &baked, PATH_VIEW("terrain"), PATH_VIEW(KIT_DIR "/terrain.glb"), &err), err.message);
    ASSERT_TRUE_MSG(create_directory(PATH_VIEW(ASSET_TEST_DIR), &err), err.message);
    ASSERT_TRUE_MSG(asset_pack_write(&baked, PATH_VIEW(ASSET_TEST_DIR "/terrain.pak"), &err), err.message);

    /* Pretend an older build wrote 24-byte vertices. */
    ByteView file = {0};
    ASSERT_TRUE_MSG(read_asset_file(PATH_VIEW(ASSET_TEST_DIR "/terrain.pak"), arena, 1u << 20, &file, &err),
                    err.message);
    AssetPackHeader header;
    memcpy(&header, file.data, sizeof(header));
    header.tables[PACK_VERTICES].row_size = 24;
    PlatformFile out = {0};
    ASSERT_TRUE_MSG(create_file(PATH_VIEW(ASSET_TEST_DIR "/terrain_old.pak"), &out, &err), err.message);
    ASSERT_TRUE_MSG(write_file(&out, (ByteView){ .data = (const unsigned char *)&header, .length = sizeof(header) }, &err), err.message);
    ASSERT_TRUE_MSG(write_file(&out, (ByteView){ .data = file.data + sizeof(header), .length = file.length - sizeof(header) }, &err),
                    err.message);
    ASSERT_TRUE_MSG(close_file(&out, &err), err.message);

    const size_t before = arena->used;
    AssetTables loaded = {0};
    EXPECT_FALSE(asset_pack_read(PATH_VIEW(ASSET_TEST_DIR "/terrain_old.pak"), arena, 1u << 20, &loaded, &err));
    EXPECT_TRUE(strstr(err.message, "row size 24 (expected 28)") != NULL);
    EXPECT_EQ(before, arena->used);
}
```

The `memcmp` comparisons in the first test are valid because every byte of every row was written: `Vertex`'s `unused` bytes are zero, from `(Vertex){ .color = color }`. A struct with uninitialized padding would compare unequal for no visible reason.

> [!failure] Red
> `Message : asset_pack_write: not implemented`.

```c file:memory/asset_pack.c
/* sizeof each table's row, in PACK_* order. */
static const uint32_t row_sizes[PACK_TABLE_COUNT] = {
    sizeof(Model), sizeof(ModelName), sizeof(Part), sizeof(PartMesh), sizeof(Vertex), sizeof(uint16_t), sizeof(Color),
};

/* x rounded up to a multiple of 16. */
static uint32_t align16(uint32_t x)
{
    return ((x + 15u) / 16u) * 16u;
}

bool asset_pack_write(const AssetTables *tables, PathView path, Error *err)
{
    const void *rows[PACK_TABLE_COUNT] = {
        tables->models, tables->model_names, tables->parts, tables->meshes,
        tables->vertices, tables->indices, tables->palette,
    };
    const uint32_t counts[PACK_TABLE_COUNT] = {
        tables->model_count, tables->model_count, tables->part_count, tables->mesh_count,
        tables->vertex_count, tables->index_count, tables->color_count,
    };

    AssetPackHeader header = { .magic = ASSET_PACK_MAGIC, .version = ASSET_PACK_VERSION };
    uint32_t at = align16((uint32_t)sizeof(header));
    for (int i = 0; i < PACK_TABLE_COUNT; i++) {
        header.tables[i] = (AssetPackTable){ .offset = at, .count = counts[i], .row_size = row_sizes[i] };
        at = align16(at + (counts[i] * row_sizes[i]));
    }

    PlatformFile file = {0};
    if (!create_file(path, &file, err)) {
        return false;
    }
    static const unsigned char zeros[16] = {0};
    uint32_t written = (uint32_t)sizeof(header);
    bool ok = write_file(&file, (ByteView){ .data = (const unsigned char *)&header, .length = sizeof(header) }, err);
    for (int i = 0; ok && i < PACK_TABLE_COUNT; i++) {
        ByteView padding = { .data = zeros, .length = header.tables[i].offset - written };
        ByteView table = { .data = rows[i], .length = counts[i] * row_sizes[i] };
        ok = (padding.length == 0 || write_file(&file, padding, err))
            && (table.length == 0 || write_file(&file, table, err));
        written = header.tables[i].offset + (uint32_t)table.length;
    }
    Error close_err = {0};
    if (!close_file(&file, &close_err) && ok) {
        *err = close_err;
        ok = false;
    }
    return ok;
}
```

The rows are written in two passes over the same order: the first computes every offset, so the header can be written first; the second writes padding up to each offset and then the rows. `align16` rounds up, so the padding before a table is 0 to 15 bytes. Empty pieces are skipped rather than passed to `write_file`, because a zero-length write proves nothing. The header itself is 92 bytes, so the first table starts at 96.

> [!failure] Red
> The write succeeds; now `Message : asset_pack_read: not implemented`.

```c file:memory/asset_pack.c
bool asset_pack_read(PathView path, Arena *arena, size_t capacity, AssetTables *out, Error *err)
{
    const size_t mark = arena->used;
    ByteView file = {0};
    if (!read_asset_file(path, arena, capacity, &file, err)) {
        return false;
    }
    AssetPackHeader header;
    if (file.length < sizeof(header)) {
        SET_ERROR(err, "asset_pack_read: %zu bytes is too short for a header", file.length);
        arena->used = mark;
        return false;
    }
    memcpy(&header, file.data, sizeof(header));
    if (header.magic != ASSET_PACK_MAGIC || header.version != ASSET_PACK_VERSION) {
        SET_ERROR(err, "asset_pack_read: not a version %u asset pack", ASSET_PACK_VERSION);
        arena->used = mark;
        return false;
    }

    const void *rows[PACK_TABLE_COUNT];
    for (int i = 0; i < PACK_TABLE_COUNT; i++) {
        AssetPackTable t = header.tables[i];
        /* 64-bit math: offset + count * row_size can't wrap. */
        uint64_t end = (uint64_t)t.offset + ((uint64_t)t.count * t.row_size);
        if (t.row_size != row_sizes[i] || (t.offset % 16u) != 0 || end > file.length) {
            SET_ERROR(err, "asset_pack_read: table %d has row size %u (expected %u), offset %u, end %llu of %zu",
                      i, t.row_size, row_sizes[i], t.offset, (unsigned long long)end, file.length);
            arena->used = mark;
            return false;
        }
        rows[i] = file.data + t.offset;
    }
    if (header.tables[PACK_MODEL_NAMES].count != header.tables[PACK_MODELS].count) {
        SET_ERROR(err, "asset_pack_read: %u model names for %u models",
                  header.tables[PACK_MODEL_NAMES].count, header.tables[PACK_MODELS].count);
        arena->used = mark;
        return false;
    }

    /* Read-only from here: every table is exactly full. */
    AssetTables tables = {0};
    tables.model_count = header.tables[PACK_MODELS].count;
    tables.part_count = header.tables[PACK_PARTS].count;
    tables.mesh_count = header.tables[PACK_MESHES].count;
    tables.vertex_count = header.tables[PACK_VERTICES].count;
    tables.index_count = header.tables[PACK_INDICES].count;
    tables.color_count = header.tables[PACK_PALETTE].count;
    tables.limits = (AssetLimits){ tables.model_count, tables.part_count, tables.mesh_count,
                                   tables.vertex_count, tables.index_count, tables.color_count };
    tables.models = (Model *)rows[PACK_MODELS];
    tables.model_names = (ModelName *)rows[PACK_MODEL_NAMES];
    tables.parts = (Part *)rows[PACK_PARTS];
    tables.meshes = (PartMesh *)rows[PACK_MESHES];
    tables.vertices = (Vertex *)rows[PACK_VERTICES];
    tables.indices = (uint16_t *)rows[PACK_INDICES];
    tables.palette = (Color *)rows[PACK_PALETTE];
    *out = tables;
    return true;
}
```

Notes:

- **`memcpy` the header, don't cast the buffer.** The buffer is aligned, so a cast would work here. A copy is correct whatever the alignment, and it costs 92 bytes once.
- **The end of every table is checked in 64 bits.** `count * row_size` from a damaged file could exceed 32 bits and wrap to a small number that passes the check, the same overflow as Lesson 02's fit check.
- **The cast drops `const`.** `file.data` is `const unsigned char *`, and the tables' pointers aren't `const`, because the baker writes through the same struct. A loaded `AssetTables` has `limits` equal to its counts, so a bake into it would refuse every row; treat it as read-only.

> [!success] Green
> Both `AssetPack` tests pass. This lesson added 17 tests; save once more and the full run passes.

## 10. Bake on every full build

The builder builds everything, every time (Lesson 17), and now that includes the pack. `build.c` is a unity build, so add the three library files where it includes the others:

```c file:build.c
// ... existing #include "memory/builder.c" and the other library .c files ...
#include "memory/asset_pack.c"
#include "memory/asset_bake.c"
#include "memory/cgltf_impl.c"
```

Then the step, next to `compile_tests` (and `build_engine`, if you have it):

```c file:build.c
#define SPACE_KIT_DIR "assets/space_kit"
#define SPACE_KIT_PACK "out/space_kit.pak"

/* Bakes the Space Kit into SPACE_KIT_PACK. 0 on success, 1 on failure, like the other steps. */
static int bake_assets(Arena *arena)
{
    /* Room for the whole kit: 153 models, 44,247 vertices, 84,045 indices, 11 colors. */
    const AssetLimits limits = {
        .models = 256, .parts = 512, .meshes = 512, .vertices = 65536, .indices = 131072, .colors = 256,
    };
    Error err = {0};
    const size_t mark = arena->used;
    AssetTables tables;
    ByteView manifest = {0};
    bool ok = asset_tables_init(&tables, arena, limits, &err)
        && read_asset_file(PATH_VIEW(SPACE_KIT_DIR "/models.txt"), arena, 64u << 10, &manifest, &err)
        && asset_bake_manifest(&tables, PATH_VIEW(SPACE_KIT_DIR), manifest, arena, &err)
        && asset_pack_write(&tables, PATH_VIEW(SPACE_KIT_PACK), &err);
    arena->used = mark;
    if (!ok) {
        printf("build: baking the assets failed: %s\n", err.message);
        return 1;
    }
    printf("build: baked %u models (%u vertices) into " SPACE_KIT_PACK "\n", tables.model_count, tables.vertex_count);
    return 0;
}
```

And call it from `main`'s full build, so one red part makes the whole build red. After Lesson 17, `main` already collects `failed`; add one line after the `compile_tests` call:

```c file:build.c
    // ... existing: int failed = compile_tests(...); ...
    failed |= bake_assets(&arena);
    // ... existing: failed |= build_engine(&arena); return failed; ...
```

If your `main` still ends with Lesson 04's `return compile_tests(compile_command);`, change that line to three:

```c file:build.c
    int failed = compile_tests(compile_command);
    failed |= bake_assets(&arena);
    return failed;
```

Two things to adjust:

- **The builder's arena.** Lesson 04 gave it 64 KB, for command lines. The bake needs 2.1 MB of tables, 1 MB per file read, and the parse. Change `bytes` in `main` to `8u << 20`, and leave everything else alone. The arena rewinds after the bake, so later steps get the space back.
- **`build_dll` doesn't bake.** The hot-reload build compiles only the engine; the pack doesn't change when engine code does.

Then make a change to the kit trigger a build. That takes two edits.

**1. Let `directory_time` see the kit's files.** It only adds up the times of files `is_source` accepts ([Lesson 04 §6.4](04-test-watch-tutorial.md#6.4%20A%20whole%20directory)): `.c`, `.h`, `.mem`, and `.inc`. The kit is `.glb` files and `models.txt`, so without this a save in `assets/space_kit` changes nothing `devenv` looks at, and no build runs. Add both extensions, in both adapters:

```c file:msvc.c
static bool is_source(const wchar_t *name)
{
    const wchar_t *dot = wcsrchr(name, L'.');
    return dot != NULL && (wcscmp(dot, L".c") == 0 || wcscmp(dot, L".h") == 0 ||
                           wcscmp(dot, L".mem") == 0 || wcscmp(dot, L".inc") == 0 ||
                           wcscmp(dot, L".glb") == 0 || wcscmp(dot, L".txt") == 0);
}
```

```c file:posix.c
static bool is_source(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot != NULL && (strcmp(dot, ".c") == 0 || strcmp(dot, ".h") == 0 ||
                           strcmp(dot, ".mem") == 0 || strcmp(dot, ".inc") == 0 ||
                           strcmp(dot, ".glb") == 0 || strcmp(dot, ".txt") == 0);
}
```

The filter applies to every watched directory, so a `.txt` saved in `.`, `memory`, or `memory_test` now starts a build too. Today there are none. `Watch.DirectoryTimeIgnoresOtherFiles` still passes, because the file it expects to be ignored is `notes.md`. If you wrote that test from an older copy of Lesson 04, with `notes.txt`, it goes red now (`Expected == Actual`): rename the file in the test to `notes.md`.

**2. Watch the directory.** Add `"assets/space_kit"` to `directories` in `devenv.c`. If you've done Lesson 19, add it to `everything`, the set that runs a full build, not to `engine`, and raise `.count` to 4. Lesson 19's `MAX_DIRECTORIES` is 4, so the kit takes the last slot; a fifth directory needs a bigger `MAX_DIRECTORIES` (MSVC says `error C2078: too many initializers`). Stop `devenv`, run the bootstrap script, and start `.\devenv.exe` again.

> [!success] Green
> Save any source. The build prints `build: baked 153 models (44247 vertices) into out/space_kit.pak`, and `(Get-Item out\space_kit.pak).Length` is `1425404`. Edit `models.txt` (delete a line and save): the build runs again by itself, and the count drops by one. Then the tests go red: `AssetBake.TheWholeKit` checks the whole kit's counts, so a missing model is a failure, which is what that test is for. Put the line back, and the next build is green.

**Common failures:**

- **`build: baking the assets failed: asset_tables_init: the arena has 65536 bytes left`** (or less): the builder's arena is still Lesson 04's 64 KB.
- **Saving `models.txt` starts no build**, though saving a `.c` file does: `is_source` doesn't accept `.txt` yet, so the kit directory's time never changes. Do step 1 in the adapter you're running on.
- **`open_file` failed for `assets/space_kit/models.txt`**: `build.exe` runs from the repository root. If you started `devenv` elsewhere, the relative path points nowhere.
- **`LNK2005`, already defined, for `cgltf_*`**: `cgltf_impl.c` is compiled twice in one program, or a second file defines `CGLTF_IMPLEMENTATION`. Only `cgltf_impl.c` may.
- **`<name>: asset_bake_glb: cgltf result 4`** for a model you added: it's from a different exporter, without the `tmpParent` quirk but with some other problem. Open its JSON and check its scene roots and accessors against the glTF specification.

## Predict, then check

1. Add `craft_speederA` to the manifest a second time, at the end. What happens to `model_count`, `vertex_count`, and the palette? Does `asset_find_model` find the first or the second row? (`TheWholeKit` will go red; read which checks fail before you remove the line.)
2. The bake visits each model's parts breadth-first. For `turret_single`, a depth-first walk would give the same rows. Which kind of tree would give different rows, and would its parents still come first?
3. `Vertex` has three unused bytes. If you replaced the two `float normal[3]` with three signed bytes, what would `sizeof(Vertex)` be, and what would `asset_pack_read` say about the pack on disk until the next build?

## What you proved

**Tested in this lesson, on the real kit:**

- `asset_tables_init` takes all seven tables or none.
- `read_asset_file` reads a whole file into the arena, refuses one that fills the buffer, and gives the buffer back on failure.
- `asset_repair_kenney_root` removes only the `tmpParent` link, so cgltf accepts every Space Kit file.
- `asset_bake_glb` puts the root at the origin, keeps parents before children, copies only the vertices each primitive uses, assigns palette colors, leaves the tables unchanged on failure, and gives back all its scratch.
- The whole kit bakes to 153 models, 195 parts, 44,247 vertices, 84,045 indices, and 11 colors, and a failure names the model.
- A pack reads back byte for byte, and a pack written with a different row size is refused.

**What I verified, and what I didn't:** I compiled every listing in this lesson's final form with MSVC (`/std:c11 /W4`) and clang (`-std=c99 -Wall -Wextra`) in a scratch directory, against cgltf 1.15 and your 153 files, and all 17 tests passed. The intermediate red outputs quoted above are from that run, with the code changed back to the step shown. Your Lessons 01–03 functions were stand-ins there: `stdio` for the file functions and a static array for the test arena. The `build.c` step was compiled and run on its own as a unity build, not inside your builder. The `devenv` change wasn't run. A later run removed both shortcuts: this lesson on top of Lessons 00–19 exactly as written, with §10's step inside the Lesson 19 builder. `build.exe` printed `build: baked 153 models (44247 vertices) into out/space_kit.pak`, the pack was 1,425,404 bytes, and the full suite passed with no warnings on MSVC and on Linux with gcc 13. The `devenv` change still wasn't run.

**Not yet built:** nothing draws these tables. The next lessons put them on screen.

## Sources and further reading

- Richard Fabian, *Data-Oriented Design* (2018). Chapter 1 §1.2–1.3 on letting the data, not the domain model, drive design; chapter 2 §2.3–2.4 on normalizing a level file into tables, including first normal form (§2.4.2) and domain knowledge (§2.4.6); §8.4 on tables.
- Khronos, [glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html): §3.5 on scenes and nodes (the root rule that every Space Kit file breaks), §3.6 on buffers, buffer views, and accessors, and §4.4 on the GLB container.
- Johannes Kuhlmann, [cgltf](https://github.com/jkuhlmann/cgltf): read the comment block at the top of `cgltf.h` for `cgltf_options`, the memory callbacks, and the accessor read functions.
- Kenney, [Space Kit](https://kenney.nl/assets/space-kit), CC0.
