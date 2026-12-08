# 22 · Slug's first glyph: a triangle from curves

> [!info] What you'll accomplish
> 📦 **Vendor** Slug's two reference shaders, unmodified, under `third_party/slug/`.
>
> ✍️ **Write** by hand every number Slug reads for one shape: 4 curve texels, 7 band texels, and 4 vertices.
>
> 🖼️ **Draw** that shape at 400, 64, and 12 pixels, antialiased, with nothing but those numbers and the reference shaders.
>
> 🔍 **Follow** one edge pixel through the pixel shader by hand, and check your answer against the screenshot.

**Prerequisites.** Lesson [21](21-sokol-triangle-tutorial.md): sokol vendored, and `build.c` building a window program after the tests.

## Where this fits

Lesson 21 drew a triangle the usual way: the GPU filled the inside of three vertices. Slug works differently. It draws a **rectangle** around a shape, and for every pixel in the rectangle the pixel shader works out how much of that pixel is inside the shape's outline, from the outline's curves. That fraction, the **coverage**, becomes the pixel's opacity. Because the outline is curves, not a bitmap, the shape is sharp at every size.

This lesson draws a triangle that way, with every number written by hand, so you see exactly what the shaders read. Lesson 23 explains every line of the shaders and writes the code that produces these numbers for any shape.

| File | What changes | Compiled into |
| --- | --- | --- |
| `third_party/slug/SlugVertexShader.hlsl`, `SlugPixelShader.hlsl`, `LICENSE`, `LICENSE-MIT`, `README.md` | downloaded | read by `slug_demo.exe` at startup |
| `slug/slug_demo.c` | new: the program | `slug_demo.exe` |
| `build.c` | compiles `slug_demo.exe` | `build.exe` |

## 1. Vendor the shaders

Eric Lengyel published Slug in 2017 and sold it as a library. On March 17, 2026 he dedicated its patent to the public domain and published the reference shaders on GitHub. Only the shaders are public. Everything that prepares their input (reading fonts, building curves and bands, laying out text) is yours to write, and that's what Lessons 23–25 do.

```powershell
New-Item -ItemType Directory -Force third_party\slug | Out-Null
$slug = "https://raw.githubusercontent.com/EricLengyel/Slug/be3c13eb7d63f9e8aa5c583e42d92c374cb91d98"
foreach ($f in "SlugVertexShader.hlsl", "SlugPixelShader.hlsl", "LICENSE", "LICENSE-MIT", "README.md") {
    Invoke-WebRequest "$slug/$f" -OutFile "third_party\slug\$f"
}
Get-ChildItem third_party\slug | Select-Object Name, Length
```

Expected sizes: `SlugVertexShader.hlsl` 4,200 bytes and `SlugPixelShader.hlsl` 9,009. Read both now; they're short and heavily commented. Also read the `README.md`: it lists the data formats and how to choose bands, and it says that **if you distribute software that uses this code, you must give credit**. Put a line in your game's credits.

Don't edit or re-save `SlugPixelShader.hlsl`. Two comments spell "Bézier" with a Windows-1252 byte, so some editors call the file invalid UTF-8 and offer to convert it. The HLSL compiler doesn't care, and an unmodified copy is easier to compare with future versions.

## 2. What Slug reads

### 2.1 Em space and the shape

A **glyph** is a shape in its own coordinate system, **em space**. For a font, 1 em is the font size: a 16-pixel font draws 1 em as 16 pixels. For this lesson, the shape is a triangle with corners A (0, 0), B (1, 0), and C (0.5, 1), in em space, with y up:

![The triangle in em space with y up: A at (0, 0), B at (1, 0), C at (0.5, 1). Arrows show the three edges counterclockwise: curve 0 from A to B, curve 1 from B to C, curve 2 from C to A.](diagrams/22-triangle-em-space.svg)

Its outline is three curves, one per edge. Slug only understands **quadratic Bézier curves**: three points p1, p2, p3, where the curve starts at p1, ends at p3, and is pulled toward p2. A straight line from a to b is the curve { a, b, b }, with the control point on the end; Slug's README recommends exactly that. So the triangle is:

| Curve | p1 | p2 | p3 |
| --- | --- | --- | --- |
| 0: A to B | (0, 0) | (1, 0) | (1, 0) |
| 1: B to C | (1, 0) | (0.5, 1) | (0.5, 1) |
| 2: C to A | (0.5, 1) | (0, 0) | (0, 0) |

The edges go counterclockwise. Slug doesn't care which way, as long as a hole goes the other way (you'll draw one in Lesson 23).

### 2.2 The curve texture

The curves go into a texture so the pixel shader can read them. One texel holds four floats, which is two points: (x1, y1, x2, y2). A curve needs three points, so it takes two texels: p1 and p2 in the first, p3 in the first half of the second. The trick is that the next curve starts where this one ends, so its p1 is already in that second texel, and its p2 goes in the second half. A contour of n curves takes n + 1 texels:

| Texel x | xy | zw | Read as |
| --- | --- | --- | --- |
| 0 | A (0, 0) | B (1, 0) | curve 0's p1, p2 |
| 1 | B (1, 0) | C (0.5, 1) | curve 0's p3; curve 1's p1, p2 |
| 2 | C (0.5, 1) | A (0, 0) | curve 1's p3; curve 2's p1, p2 |
| 3 | A (0, 0) | unused | curve 2's p3 |

A curve is known by the location of its first texel: curve 0 is (0, 0), curve 1 is (1, 0), curve 2 is (2, 0).

The texture is 4,096 texels wide, a width the pixel shader assumes (`kLogBandTextureWidth 12`). Slug's README stores the points as 16-bit floats (`RGBA16F`); this track uses 32-bit floats (`RGBA32F`), so there's no float-to-half conversion to write. That doubles the memory, which is fine at this size.

### 2.3 The band texture

For each pixel, the pixel shader shoots two rays from the pixel's center: one toward +x and one toward +y. It counts the outline curves each ray crosses. That count says whether the pixel is inside (Lesson 23 explains why). It would be slow to test every curve of a glyph for every pixel, so each glyph is cut into **bands**: horizontal strips, which list the curves the +x ray of a pixel in that strip could cross, and vertical strips, which do the same for the +y ray.

This triangle is small enough for one horizontal band and one vertical band. Two rules decide what goes in a band's list:

- A **horizontal** band leaves out curves that are horizontal lines, because a ray along x can never cross them. Curve 0, A to B, is left out. A **vertical** band leaves out vertical lines; the triangle has none.
- The list is sorted by the curves' **largest x** (for a horizontal band) or **largest y** (for a vertical band), largest first. The shader stops as soon as a curve lies entirely behind the pixel. That's only correct if every curve after it does too.

The band texture holds two 16-bit unsigned integers per texel. The glyph's band data starts at a location you choose, here texel (0, 0). First come the band **headers**, one per band: the horizontal bands, then the vertical ones. Each header is (number of curves, offset of the list from the glyph's location). The lists follow, one texel per curve: the location of the curve's first texel.

| Texel x | Values | Meaning |
| --- | --- | --- |
| 0 | (2, 2) | horizontal band 0: 2 curves, list at x + 2 |
| 1 | (3, 4) | vertical band 0: 3 curves, list at x + 4 |
| 2 | (1, 0) | curve 1, B to C: largest x 1.0 |
| 3 | (2, 0) | curve 2, C to A: largest x 0.5 |
| 4 | (1, 0) | curve 1: largest y 1.0 |
| 5 | (2, 0) | curve 2: largest y 1.0 |
| 6 | (0, 0) | curve 0, A to B: largest y 0.0 |

### 2.4 The vertices

The triangle is drawn as a rectangle, two GPU triangles, around its em square. The vertex shader reads five `float4` attributes per corner:

| Attribute | Holds | For the bottom-left corner of a 400-pixel triangle at (50, 100) |
| --- | --- | --- |
| `pos` | object-space position (xy) and outward normal (zw) | (50, 100, −1, −1) |
| `tex` | em-space position (xy); glyph location (z) and band counts (w), as integer bits | (0, 0, bits 0, bits 0) |
| `jac` | how far em space moves per object-space unit: the inverse Jacobian | (1/400, 0, 0, 1/400) |
| `bnd` | band scale (xy) and offset (zw): band index = em × scale + offset | (1, 1, 0, 0) |
| `col` | color, premultiplied by its alpha | (1, 0.8, 0.2, 1) |

Three of these need a word:

- **Object space** is whatever the matrix uniform maps to the screen. Here it's pixels, with y up and the origin at the window's bottom-left corner.
- **The normal** says which way the corner moves when the vertex shader grows the rectangle by half a pixel on every side. Without that growth, pixels whose centers fall just outside the rectangle would never run the pixel shader, and the edges would be cut off sharp instead of blended. Lesson 23 works through the math.
- **`tex.z` and `tex.w` are integers stored in floats.** `tex.z` holds the glyph's band location: x in the low 16 bits, y in the high 16. `tex.w` holds the highest vertical band index in its low 16 bits and the highest horizontal band index in bits 16–23. The vertex shader reads them back with `asuint`, which reinterprets the bits, so you must store the bits with `memcpy`, not convert the number. `(float)7` is 7.0, whose bits are `0x40E00000`, not 7. For this glyph everything is 0, and the bits of 0 are 0.0f, so the mistake would stay hidden until Lesson 23's second glyph.

### 2.5 The uniforms

The vertex shader also reads a constant buffer, `ParamStruct`: the four **rows** of the object-to-clip matrix, then the viewport size in pixels. For object space in pixels with y up:

```text
clip x = (2 / width)  · x − 1
clip y = (2 / height) · y − 1
clip w = 1
```

So row 0 is (2 / width, 0, 0, −1), row 1 is (0, 2 / height, 0, −1), row 2 is all zeros (depth 0), and row 3 is (0, 0, 0, 1). The shader never reads the third component of a row, because a glyph has no z: it computes each clip coordinate as `p.x * row.x + p.y * row.y + row.w`.

## 3. The program

Put this in `slug/slug_demo.c`:

```c file:slug/slug_demo.c
// Lesson 22: Slug draws a triangle from curve and band data written by hand,
// using Eric Lengyel's reference shaders unmodified.

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SOKOL_IMPL
#define SOKOL_D3D11
#include "../third_party/sokol/sokol_app.h"
#include "../third_party/sokol/sokol_gfx.h"
#include "../third_party/sokol/sokol_log.h"
#include "../third_party/sokol/sokol_glue.h"

// Both textures are 4096 texels wide: the pixel shader wraps band offsets at
// that width (kLogBandTextureWidth 12).
#define SLUG_TEXTURE_WIDTH 4096

// One texel holds two control points: (x1, y1, x2, y2). A curve is three
// points, so it uses two texels, and the next curve of the same contour
// starts on the second one, because it begins where this one ends.
static float curve_texels[SLUG_TEXTURE_WIDTH][4] = {
    { 0.0f, 0.0f,   1.0f, 0.0f },  // x = 0: curve 0 starts here: A, B
    { 1.0f, 0.0f,   0.5f, 1.0f },  // x = 1: curve 0 ends at B; curve 1 starts: B, C
    { 0.5f, 1.0f,   0.0f, 0.0f },  // x = 2: curve 1 ends at C; curve 2 starts: C, A
    { 0.0f, 0.0f,   0.0f, 0.0f },  // x = 3: curve 2 ends at A
};

// One texel holds two 16-bit unsigned integers.
static uint16_t band_texels[SLUG_TEXTURE_WIDTH][2] = {
    { 2, 2 },  // x = 0: horizontal band 0: 2 curves, list at glyph x + 2
    { 3, 4 },  // x = 1: vertical band 0: 3 curves, list at glyph x + 4
    { 1, 0 },  // x = 2: curve 1 (B to C), max x 1.0
    { 2, 0 },  // x = 3: curve 2 (C to A), max x 0.5
    { 1, 0 },  // x = 4: curve 1, max y 1.0
    { 2, 0 },  // x = 5: curve 2, max y 1.0
    { 0, 0 },  // x = 6: curve 0 (A to B), max y 0.0
};

typedef struct SlugVertex {
    float pos[4];  // object-space corner (xy) and outward normal (zw)
    float tex[4];  // em-space corner (xy), packed glyph location (z), packed band maxima (w)
    float jac[4];  // inverse Jacobian: em-space change per object-space change
    float bnd[4];  // band scale (xy) and band offset (zw)
    float col[4];  // premultiplied color
} SlugVertex;

typedef struct SlugParams {
    float matrix[4][4];  // rows of the object-to-clip matrix
    float viewport[4];   // width and height in pixels, then unused
} SlugParams;

static float float_from_bits(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

// One quad around the em square [0, 1] x [0, 1], placed at (x, y) in pixels,
// size pixels per em.
static void triangle_quad(float x, float y, float size, SlugVertex out[4])
{
    static const float corner[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    const uint32_t glyph_location = 0u | (0u << 16);  // band data starts at texel (0, 0)
    const uint32_t band_maxima = 0u | (0u << 16);     // one vertical band, one horizontal band
    for (int i = 0; i < 4; ++i) {
        float ex = corner[i][0];
        float ey = corner[i][1];
        out[i] = (SlugVertex){
            .pos = { x + (ex * size), y + (ey * size), (ex * 2.0f) - 1.0f, (ey * 2.0f) - 1.0f },
            .tex = { ex, ey, float_from_bits(glyph_location), float_from_bits(band_maxima) },
            .jac = { 1.0f / size, 0.0f, 0.0f, 1.0f / size },
            .bnd = { 1.0f, 1.0f, 0.0f, 0.0f },
            .col = { 1.0f, 0.8f, 0.2f, 1.0f },
        };
    }
}

static char *read_text_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        printf("slug_demo: can't open %s; run from the repository root\n", path);
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    char *text = malloc((size_t)size + 1);
    if (text != NULL && fread(text, 1, (size_t)size, file) == (size_t)size) {
        text[size] = '\0';
    } else {
        free(text);
        text = NULL;
    }
    fclose(file);
    return text;
}

#define GLYPH_COUNT 3

static struct {
    sg_pipeline pipeline;
    sg_bindings bindings;
    int index_count;
} state;

static void init(void)
{
    sg_setup(&(sg_desc){
        .environment = sglue_environment(),
        .logger.func = slog_func,
    });

    char *vertex_source = read_text_file("third_party/slug/SlugVertexShader.hlsl");
    char *pixel_source = read_text_file("third_party/slug/SlugPixelShader.hlsl");
    if (vertex_source == NULL || pixel_source == NULL) {
        sapp_quit();
        return;
    }

    sg_shader shader = sg_make_shader(&(sg_shader_desc){
        .vertex_func = { .source = vertex_source, .d3d11_target = "vs_5_0" },
        .fragment_func = { .source = pixel_source, .d3d11_target = "ps_5_0" },
        .attrs = {
            [0] = { .hlsl_sem_name = "ATTRIB", .hlsl_sem_index = 0 },
            [1] = { .hlsl_sem_name = "ATTRIB", .hlsl_sem_index = 1 },
            [2] = { .hlsl_sem_name = "ATTRIB", .hlsl_sem_index = 2 },
            [3] = { .hlsl_sem_name = "ATTRIB", .hlsl_sem_index = 3 },
            [4] = { .hlsl_sem_name = "ATTRIB", .hlsl_sem_index = 4 },
        },
        .uniform_blocks[0] = {
            .stage = SG_SHADERSTAGE_VERTEX,
            .size = sizeof(SlugParams),
            .hlsl_register_b_n = 0,
        },
        .views = {
            [0].texture = {
                .stage = SG_SHADERSTAGE_FRAGMENT,
                .image_type = SG_IMAGETYPE_2D,
                .sample_type = SG_IMAGESAMPLETYPE_UNFILTERABLE_FLOAT,
                .hlsl_register_t_n = 0,
            },
            [1].texture = {
                .stage = SG_SHADERSTAGE_FRAGMENT,
                .image_type = SG_IMAGETYPE_2D,
                .sample_type = SG_IMAGESAMPLETYPE_UINT,
                .hlsl_register_t_n = 1,
            },
        },
    });
    free(vertex_source);
    free(pixel_source);
    if (sg_query_shader_state(shader) != SG_RESOURCESTATE_VALID) {
        printf("slug_demo: the Slug shaders didn't compile; the sokol errors above say why\n");
        sapp_quit();
        return;
    }

    state.pipeline = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = shader,
        .index_type = SG_INDEXTYPE_UINT16,
        .layout.attrs = {
            [0] = { .format = SG_VERTEXFORMAT_FLOAT4 },
            [1] = { .format = SG_VERTEXFORMAT_FLOAT4 },
            [2] = { .format = SG_VERTEXFORMAT_FLOAT4 },
            [3] = { .format = SG_VERTEXFORMAT_FLOAT4 },
            [4] = { .format = SG_VERTEXFORMAT_FLOAT4 },
        },
        .colors[0].blend = {
            .enabled = true,
            .src_factor_rgb = SG_BLENDFACTOR_ONE,
            .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
            .src_factor_alpha = SG_BLENDFACTOR_ONE,
            .dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
        },
    });

    SlugVertex vertices[GLYPH_COUNT * 4];
    triangle_quad(50.0f, 100.0f, 400.0f, &vertices[0]);
    triangle_quad(500.0f, 100.0f, 64.0f, &vertices[4]);
    triangle_quad(600.0f, 100.0f, 12.0f, &vertices[8]);
    uint16_t indices[GLYPH_COUNT * 6];
    for (uint16_t g = 0; g < GLYPH_COUNT; ++g) {
        uint16_t v = (uint16_t)(g * 4);
        uint16_t *out = &indices[g * 6];
        out[0] = v;
        out[1] = (uint16_t)(v + 1);
        out[2] = (uint16_t)(v + 2);
        out[3] = v;
        out[4] = (uint16_t)(v + 2);
        out[5] = (uint16_t)(v + 3);
    }
    state.bindings.vertex_buffers[0] = sg_make_buffer(&(sg_buffer_desc){
        .data = SG_RANGE(vertices),
    });
    state.bindings.index_buffer = sg_make_buffer(&(sg_buffer_desc){
        .usage.index_buffer = true,
        .data = SG_RANGE(indices),
    });

    sg_image curves = sg_make_image(&(sg_image_desc){
        .width = SLUG_TEXTURE_WIDTH,
        .height = 1,
        .pixel_format = SG_PIXELFORMAT_RGBA32F,
        .data = SG_RANGE(curve_texels),
    });
    sg_image bands = sg_make_image(&(sg_image_desc){
        .width = SLUG_TEXTURE_WIDTH,
        .height = 1,
        .pixel_format = SG_PIXELFORMAT_RG16UI,
        .data = SG_RANGE(band_texels),
    });
    state.bindings.views[0] = sg_make_view(&(sg_view_desc){ .texture.image = curves });
    state.bindings.views[1] = sg_make_view(&(sg_view_desc){ .texture.image = bands });
    state.index_count = GLYPH_COUNT * 6;
}

static void frame(void)
{
    // init() sets index_count last; 0 means it failed and asked to quit.
    if (state.index_count == 0) {
        return;
    }
    float width = sapp_widthf();
    float height = sapp_heightf();
    // Object space is pixels with y up and the origin at the bottom left.
    SlugParams params = {
        .matrix = {
            { 2.0f / width, 0.0f, 0.0f, -1.0f },
            { 0.0f, 2.0f / height, 0.0f, -1.0f },
            { 0.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 0.0f, 1.0f },
        },
        .viewport = { width, height, 0.0f, 0.0f },
    };

    sg_begin_pass(&(sg_pass){
        .action.colors[0] = {
            .load_action = SG_LOADACTION_CLEAR,
            .clear_value = { 0.1f, 0.1f, 0.12f, 1.0f },
        },
        .swapchain = sglue_swapchain(),
    });
    sg_apply_pipeline(state.pipeline);
    sg_apply_bindings(&state.bindings);
    sg_apply_uniforms(0, &SG_RANGE(params));
    sg_draw(0, state.index_count, 1);
    sg_end_pass();
    sg_commit();
}

static void cleanup(void)
{
    sg_shutdown();
}

sapp_desc sokol_main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    return (sapp_desc){
        .init_cb = init,
        .frame_cb = frame,
        .cleanup_cb = cleanup,
        .width = 800,
        .height = 600,
        .window_title = "slug",
        .logger.func = slog_func,
    };
}
```

What's new compared with Lesson 21:

- **The shaders come from files.** `read_text_file` reads them at startup, relative to the current directory, so run the program from the repository root, as `devenv` does. Changing a shader means restarting the program, not rebuilding it.
- **Five attributes with one semantic.** The vertex shader takes `float4 attrib[5] : ATTRIB`. D3D11 names the elements of an array input `ATTRIB0` to `ATTRIB4`, so each attribute gives the name `ATTRIB` and its index.
- **Shader Model 5.** `.d3d11_target` asks for `vs_5_0` and `ps_5_0`, which every D3D11 GPU supports.
- **Two textures, no samplers.** The pixel shader reads texels with `Load`, which takes integer coordinates and never filters, so there's nothing to sample. The shader declares `curveTexture : register(t0)` and `bandTexture : register(t1)`. Each `.views[]` entry says which register, which stage, and what kind of values: a 32-bit float texture can't be filtered on every GPU, so it's `UNFILTERABLE_FLOAT`, and the band texture is `UINT`. In this sokol version a shader binds a **view** of an image, made with `sg_make_view`.
- **Premultiplied blending.** The pixel shader returns `color × coverage`. With `col` premultiplied, the right blend is `ONE, ONE_MINUS_SRC_ALPHA`: the shape's color added, the background scaled by what the shape leaves.
- **Two guards.** If a file is missing or a shader doesn't compile, `init` prints why and asks to quit. `frame` still runs once more before the window closes, so it draws only when `init` finished, which it marks by setting `index_count` last.

## 4. Build and run

Add a second command to `build.c`, under `COMPILE_TRIANGLE`:

```c file:build.c
#define COMPILE_SLUG_DEMO                         \
	"cl /nologo /std:c11 /W4 /Zi /Od"             \
	" /Fo:out\\ /Fd:out\\ /Fe:out\\slug_demo.exe" \
	" slug\\slug_demo.c"
```

and run it after `COMPILE_TRIANGLE`:

```c file:build.c
	if (system(COMPILE_SLUG_DEMO) != 0) {
		printf("build: compiling the Slug demo failed\n");
		return 1;
	}
```

> [!success] Green
> Save. `devenv` prints `=== PASS ===`. Run `out\slug_demo.exe` from the repository root: three gold triangles with their bottom edges 100 pixels above the window's bottom: 400 pixels tall at the left, 64 pixels in the middle, and 12 pixels at the right. Zoom in on a screenshot: every edge has one row of in-between pixels, and the 12-pixel triangle's tip fades out instead of ending in a jagged step.

If the window opens and closes, the terminal says why: `slug_demo: can't open third_party/slug/SlugVertexShader.hlsl; run from the repository root`, or `slug_demo: the Slug shaders didn't compile; the sokol errors above say why`, after the compiler's own message. With the window open, a save fails with `LNK1168`, as in Lesson 21: close it first.

## 5. Follow one pixel by hand

Here is one pixel of the screenshot I took while testing this lesson: column 149, row 300 from the top of the 800 × 600 window, on the big triangle's left edge. Its color was (83, 70, 36). The background is (25, 25, 31) and gold is (255, 204, 51), so its red channel is (83 − 25) / (255 − 25) = 25% of the way to gold. Here's why, line by line through `SlugRender` in `SlugPixelShader.hlsl`.

**Where is the pixel in em space?** Its center in object space is (149.5, 299.5): rows count from the top, so y = 600 − 300 − 0.5. The big triangle has its em origin at (50, 100) and 400 pixels per em, so its em coordinates are ((149.5 − 50) / 400, (299.5 − 100) / 400) = (0.24875, 0.49875). That's what `renderCoord` holds, interpolated from the corners' `tex.xy`. `fwidth(renderCoord)` is 1/400 em per pixel, so `pixelsPerEm` is 400.

**Which bands?** `bandIndex = clamp(int(renderCoord × (1, 1) + (0, 0)), 0, bandMax)` = (0, 0). The horizontal band's header is at texel 0: (2, 2), so two curves, listed at texels 2 and 3: curve 1, then curve 2.

**The +x ray.** Each curve is moved so the pixel's center is the origin, and the shader looks at the signs of the three y values.

- **Curve 1, B to C.** Relative to the pixel, its points are (0.75125, −0.49875), (0.25125, 0.50125), (0.25125, 0.50125). Its largest x is positive, so the curve isn't behind the pixel and the loop goes on. The y signs are −, +, +: it starts below the ray and ends above it, so it crosses upward once. `CalcRootCode` returns `0x0100`: only root 2 counts. Solving y(t) = 0 gives the crossing at x = 0.501875 em from the pixel, which is 200.75 pixels: far to the right, so `xcov -= saturate(200.75 + 0.5)` subtracts 1. Its weight, `saturate(1 − 2 × 200.75)`, is 0. Now `xcov` = −1.
- **Curve 2, C to A.** Points (0.25125, 0.50125), (−0.24875, −0.49875), (−0.24875, −0.49875); y signs +, −, −: it crosses downward once, and the code is `0x0001`, root 1. The crossing is at x = 0.000625 em: **0.25 pixels** right of the center. `xcov += saturate(0.25 + 0.5)` adds 0.75. The weight is `saturate(1 − 2 × 0.25)` = 0.5. Now `xcov` = −0.25 and `xwgt` = 0.5.

Read that as: the +x ray from a point a little left of this pixel would cross both edges (−1 + 1 = 0: outside); from a point a little right of the left edge, only the right edge (−1: inside). The pixel spans from 0.5 pixels left of its center to 0.5 right; the left edge is 0.25 right of the center, so 0.25 of the pixel's width is inside. That's the −0.25. The sign only says which way the outline turns, and the shader takes the absolute value at the end.

**The +y ray.** The vertical header is at texel 1: (3, 4), so three curves at texels 4, 5, 6: curves 1, 2, 0.

- **Curve 1**: x relative to the pixel is 0.75125, 0.25125, 0.25125: all on one side, code 0, skipped.
- **Curve 2**: x signs +, −, −, code `0x0001`. Solving x(t) = 0 gives the crossing at y = −0.00125 em, which is −0.5 pixels: right at the bottom of the pixel. `ycov -= saturate(−0.5 + 0.5)` subtracts 0, and the weight is `saturate(1 − 2 × 0.5)` = 0.
- **Curve 0**: its largest y relative to the pixel is −0.49875 em, −199.5 pixels: entirely below the pixel, so the loop **breaks**. Curve 0 was last in the list because its largest y is the smallest.

So `ycov` = 0 and `ywgt` = 0.

**Combine.** `CalcCoverage` weights each ray's coverage by how close its nearest crossing was to the pixel's center:

```text
max(|xcov · xwgt + ycov · ywgt| / max(xwgt + ywgt, 1/65536), min(|xcov|, |ycov|))
  = max(|−0.25 · 0.5 + 0| / 0.5, min(0.25, 0))
  = 0.25
```

The pixel shader returns gold × 0.25, and the blend puts it over the background: 25 + 0.25 × (255 − 25) = 82.5, and the screenshot says 83.

## Predict, then check

1. In the band texture, swap the values at texels 2 and 3, so the horizontal band lists curve 2 before curve 1. Which pixels change, and why? Use the loop's `break`. (I ran it: write down your answer before you try.)
2. The 12-pixel triangle is at (600, 100). What coverage does the pixel centered on its exact left corner get? Trace the rays: which curves cross them?
3. Change `.col` to (1, 0.8, 0.2, 0.5) without multiplying the color by 0.5. Is the result half-transparent gold? What does `ONE, ONE_MINUS_SRC_ALPHA` do with a color that wasn't premultiplied?

## What you proved

**Tested in this lesson:** the reference shaders compile under Shader Model 5 and draw a shape from your data, antialiased, at 400, 64, and 12 pixels; a pixel on an edge gets the coverage you'd compute by hand.

**What I verified, and what I didn't:** I built and ran this exact program and took the screenshot that §5 reads its pixel from. I checked §5's numbers with the C port of the pixel shader from Lesson 23, which gives 0.24998 for that pixel. The first prediction was also run, on the GPU and in the port. The other two predictions were not run.

## Sources and further reading

- Eric Lengyel, [Slug reference shaders](https://github.com/EricLengyel/Slug), and the README's "Tips and Tricks" on texture formats, bands, and straight lines.
- Eric Lengyel, ["A Decade of Slug"](https://terathon.com/blog/decade-slug.html) (2026): what changed since the paper, including dynamic dilation and the removal of band splitting and supersampling.
- Eric Lengyel, ["GPU-Centered Font Rendering Directly from Glyph Outlines"](https://jcgt.org/published/0006/02/02/), *Journal of Computer Graphics Techniques* 6(2), 2017: the algorithm. Lesson 23 follows it.
