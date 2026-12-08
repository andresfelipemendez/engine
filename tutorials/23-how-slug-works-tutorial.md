# 23 · How Slug works: the shaders, ported to C and tested

> [!info] What you'll accomplish
> 🧮 **Port** Slug's pixel shader and its vertex dilation to C, line for line, so every step can be called from a test.
>
> 🏗️ **Build** the curve and band textures for any shape with `slug_add_glyph`, and prove it reproduces Lesson 22's hand-written data exactly.
>
> ✅ **Check** coverage against two independent answers: a winding count and an 8 × 8 supersampled rasterizer.
>
> 🍩 **Draw** a ring with a hole, at three sizes, from the builder.

**Prerequisites.** Lesson [22](22-slug-first-glyph-tutorial.md): the Slug shaders drawing your hand-written triangle.

## Where this fits

Lesson 22 showed *what* Slug reads. This lesson explains *why each number is what it is*, by writing the code that produces those numbers and by porting the code that reads them. When you're done you'll understand every line of both shaders, and you'll have the builder that Lesson 24 feeds fonts into and Lesson 25 feeds SVG icons into.

Why port a shader to C? A shader can't be unit tested: you can't call it with a sample position and look at what it returns. A faithful C port can. Each line of `slug_coverage` below matches a line of `SlugRender` in `SlugPixelShader.hlsl`, so the tests check both the builder's output and the shader's logic. If the port drifts from the shader, the tests stop meaning anything, so keep it literal: same names where possible, same order, same constants.

| File | What changes | Compiled into |
| --- | --- | --- |
| `slug/slug.h` | new: types and five functions | — |
| `slug/slug.c` | new: built in four stages | `memory_test.exe`, `slug_demo.exe` |
| `memory_test/slug_test.c` | new: 16 tests, added in four parts | `memory_test.exe` |
| `slug/slug_demo.c` | uses the builder; draws a ring | `slug_demo.exe` |
| `build.c` | compiles `slug.c` into the tests and the demo | `build.exe` |

Here is how the HLSL names map to the C port:

| HLSL | C | Why |
| --- | --- | --- |
| `float2`, `float4` | `Float2`, `Float4` | small structs; the port spells out each component |
| `asuint(x)` | `bits_from_float(x)` | reinterpret the bits with `memcpy`, never a cast |
| `saturate(x)` | `saturate(x)` | clamp to [0, 1] |
| `curveTexture.Load(...)` | `load_curve` | the atlas arrays stand in for the textures |
| `bandTexture.Load(...)` | `band_texel` | |
| `fwidth(renderCoord)` | the `pixels_per_em` arguments | a test chooses the pixel size directly |
| `vresult.texcoord`, `glyph`, `banding` | the `SlugVertex` passed to `slug_coverage` | the values the vertex shader unpacks |

## 1. The header

Put this in `slug/slug.h`:

```c file:slug/slug.h
#ifndef SLUG_H
#define SLUG_H

#include <stdbool.h>
#include <stdint.h>

#include "../error.h"

// Both textures are this many texels wide. The pixel shader assumes it
// (kLogBandTextureWidth 12) when it wraps a band list onto the next row.
#define SLUG_TEXTURE_WIDTH 4096

// Bands overlap by this much, in em units, so a curve that ends exactly on a
// band boundary is in both bands even after rounding.
#define SLUG_BAND_EPSILON (1.0f / 1024.0f)

// The most curves one glyph may have; sized for the builder's stack arrays.
#define SLUG_MAX_GLYPH_CURVES 1024

typedef struct SlugPoint {
    float x, y;
} SlugPoint;

// A quadratic Bezier curve in em space. A straight line from a to b is
// { a, b, b }.
typedef struct SlugQuad {
    SlugPoint p1, p2, p3;
} SlugQuad;

// The two textures, as arrays the caller owns. Texel i is at
// (i % SLUG_TEXTURE_WIDTH, i / SLUG_TEXTURE_WIDTH).
typedef struct SlugAtlas {
    float (*curves)[4];
    uint32_t curve_count;
    uint32_t curve_capacity;
    uint16_t (*bands)[2];
    uint32_t band_count;
    uint32_t band_capacity;
} SlugAtlas;

// One row per glyph (or per color layer of an icon).
typedef struct SlugGlyph {
    float x0, y0, x1, y1;  // em-space bounds of the control points
    uint16_t band_x;       // where the glyph's band headers start
    uint16_t band_y;
    uint16_t h_bands;      // horizontal bands, 1..256
    uint16_t v_bands;      // vertical bands, 1..256
} SlugGlyph;

// The vertex the reference vertex shader reads: five float4 attributes.
typedef struct SlugVertex {
    float pos[4];  // object-space corner (xy) and outward normal (zw)
    float tex[4];  // em-space corner (xy), packed glyph location (z), packed band maxima (w)
    float jac[4];  // inverse Jacobian: em-space change per object-space change
    float bnd[4];  // band scale (xy) and band offset (zw)
    float col[4];  // premultiplied color
} SlugVertex;

// Adds one glyph's curves and bands to the atlas. On failure the atlas is
// unchanged.
bool slug_add_glyph(SlugAtlas *atlas, const SlugQuad *quads, uint32_t quad_count,
                    uint32_t h_bands, uint32_t v_bands, SlugGlyph *glyph, Error *err);

// Four vertices for one glyph drawn with its em square scaled by `scale`
// object units and its em origin at (x, y). Corners go counterclockwise from
// the bottom left.
void slug_glyph_vertices(const SlugGlyph *glyph, float x, float y, float scale,
                         const float color[4], SlugVertex out[4]);

// ---- The reference shaders, ported to C for tests ----

// Root eligibility for a curve already relative to the sample: bit 0 says
// root 1 counts, bit 8 says root 2 counts.
uint32_t slug_root_code(float y1, float y2, float y3);

// The pixel shader's coverage for em-space sample (x, y), with the pixel size
// given directly instead of by fwidth().
// The glyph's band data comes from one of its vertices, as on the GPU.
float slug_coverage(const SlugAtlas *atlas, const SlugVertex *vertex, float x, float y,
                    float pixels_per_em_x, float pixels_per_em_y);

// The vertex shader's dilation of one vertex: returns the moved object-space
// position in moved_pos and the matching em-space coordinate in moved_tex.
void slug_dilate(const SlugVertex *vertex, const float matrix[4][4], float viewport_width,
                 float viewport_height, float moved_pos[2], float moved_tex[2]);

#endif
```

Three choices to notice:

- **The caller owns the textures.** `SlugAtlas` holds pointers to arrays and their capacities. `slug.c` never allocates; it fills the arrays and moves the counts forward. The demo uses `static` arrays, the tests use `static` arrays, and later the engine can put them in its own memory block. That's the same rule as the rest of the engine: the host owns pages, the code owns their meaning.
- **A glyph is a row of plain data.** `SlugGlyph` is what you keep per glyph: its em-space bounds, where its band data starts, and its band counts. It has no pointers. A font in Lesson 24 is an array of these.
- **`SlugVertex` is the vertex shader's input, in order.** Five `float4`s, 80 bytes, the layout the pipeline already describes.
- **`../error.h` is the repository's `Error`.** It's the file at the repository root, already in your checkout: `typedef struct Error { char message[256]; } Error;` and `SET_ERROR(err, ...)`, which `snprintf`s into it. It's the same `Error` the platform layer and the memory library use, so a Slug failure reads like any other. If you're doing this track right after Lesson 00, you don't need Lesson 01 for it; just check that `error.h` includes `<stdio.h>` (Lesson 01 §1.2 adds it if yours doesn't).

## 2. Stubs, the first tests, and the build

Start `slug/slug.c` with a stub for every function, so the tests compile and fail for the right reason:

```c file:slug/slug.c
#include "slug.h"

#include <math.h>
#include <string.h>

bool slug_add_glyph(SlugAtlas *atlas, const SlugQuad *quads, uint32_t quad_count,
                    uint32_t h_bands, uint32_t v_bands, SlugGlyph *glyph, Error *err)
{
    (void)atlas;
    (void)quads;
    (void)quad_count;
    (void)h_bands;
    (void)v_bands;
    (void)glyph;
    SET_ERROR(err, "slug_add_glyph: not implemented");
    return false;
}

void slug_glyph_vertices(const SlugGlyph *glyph, float x, float y, float scale,
                         const float color[4], SlugVertex out[4])
{
    (void)glyph;
    (void)x;
    (void)y;
    (void)scale;
    (void)color;
    memset(out, 0, sizeof(SlugVertex) * 4);
}

uint32_t slug_root_code(float y1, float y2, float y3)
{
    (void)y1;
    (void)y2;
    (void)y3;
    return 0u;
}

float slug_coverage(const SlugAtlas *atlas, const SlugVertex *vertex, float x, float y,
                    float pixels_per_em_x, float pixels_per_em_y)
{
    (void)atlas;
    (void)vertex;
    (void)x;
    (void)y;
    (void)pixels_per_em_x;
    (void)pixels_per_em_y;
    return 0.0f;
}

void slug_dilate(const SlugVertex *vertex, const float m[4][4], float viewport_width,
                 float viewport_height, float moved_pos[2], float moved_tex[2])
{
    (void)vertex;
    (void)m;
    (void)viewport_width;
    (void)viewport_height;
    moved_pos[0] = 0.0f;
    moved_pos[1] = 0.0f;
    moved_tex[0] = 0.0f;
    moved_tex[1] = 0.0f;
}
```

Start `memory_test/slug_test.c` with the first of its four parts:

```c file:memory_test/slug_test.c
#include "utest.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../slug/slug.h"

// ---- Root eligibility ----

UTEST(SlugRootCode, ADownwardCrossingCountsRootOne)
{
    EXPECT_EQ(0x0001u, slug_root_code(1.0f, 0.5f, -1.0f));
}

UTEST(SlugRootCode, AnUpwardCrossingCountsRootTwo)
{
    EXPECT_EQ(0x0100u, slug_root_code(-1.0f, -0.5f, 1.0f));
}

UTEST(SlugRootCode, ACurveOnOneSideCountsNothing)
{
    EXPECT_EQ(0u, slug_root_code(1.0f, 2.0f, 3.0f));
    EXPECT_EQ(0u, slug_root_code(-1.0f, -2.0f, -3.0f));
}

// The whole table, from three rules about where a quadratic can cross y = 0.
UTEST(SlugRootCode, FollowsTheRulesForEverySignPattern)
{
    for (int pattern = 0; pattern < 8; ++pattern) {
        bool below1 = (pattern & 1) != 0;
        bool below2 = (pattern & 2) != 0;
        bool below3 = (pattern & 4) != 0;
        uint32_t expected;
        if (below1 != below3) {
            // The ends are on opposite sides: exactly one crossing.
            expected = below3 ? 0x0001u : 0x0100u;
        } else if (below2 != below1) {
            // The ends are on one side and the middle point on the other:
            // two crossings or none.
            expected = 0x0101u;
        } else {
            // All three points on one side: the curve stays in their hull.
            expected = 0u;
        }
        uint32_t code = slug_root_code(below1 ? -1.0f : 1.0f, below2 ? -1.0f : 1.0f, below3 ? -1.0f : 1.0f);
        EXPECT_EQ_MSG(expected, code, "sign pattern");
    }
}
```

In `build.c`, compile both into the tests and the Slug source into the demo. Name the Slug sources once, because the tests and the demo must agree:

```c file:build.c
#define SLUG_SOURCES " slug\\slug.c"
```

then add `" memory_test\\slug_test.c"` and `SLUG_SOURCES` to the end of `COMPILE_TESTS`, and `SLUG_SOURCES` to the end of `COMPILE_SLUG_DEMO`:

```c file:build.c
#define COMPILE_TESTS                           \
	"cl /nologo /std:c11 /W4 /Zi /Od /I memory" \
	" /Fo:out\\ /Fd:out\\ /Fe:" TEST_EXE        \
	" memory_test\\test_main.c"                 \
	/* ... your existing test files ... */      \
	" memory_test\\slug_test.c"                 \
	SLUG_SOURCES
```

```c file:build.c
#define COMPILE_SLUG_DEMO                         \
	"cl /nologo /std:c11 /W4 /Zi /Od"             \
	" /Fo:out\\ /Fd:out\\ /Fe:out\\slug_demo.exe" \
	" slug\\slug_demo.c"                          \
	SLUG_SOURCES
```

`slug_demo.c` doesn't call `slug.c` yet, but linking it in now means §8 needs no build change.

**The counts in Lessons 23 to 25 are Slug's tests only.** Your test program also runs every test you already have: at least Lesson 00's `Bootstrap.RunsATest`, so right after Lesson 00 each `PASSED` line shows one more than these lessons quote (`2 tests` in the red below, `17` at the end of this lesson), and after Lesson 20 about 400 more. To see exactly the quoted numbers, run only the Slug suites: `out\memory_test.exe --filter=Slug*`.

> [!failure] Red
> Save. Three root tests fail and one passes:
> ```
> memory_test\slug_test.c:13: Failure (Expected == Actual)
> [  FAILED  ] SlugRootCode.ADownwardCrossingCountsRootOne
> memory_test\slug_test.c:18: Failure (Expected == Actual)
> [  FAILED  ] SlugRootCode.AnUpwardCrossingCountsRootTwo
> memory_test\slug_test.c:47: Failure (Expected == Actual) Message : sign pattern
> ...
> [  FAILED  ] SlugRootCode.FollowsTheRulesForEverySignPattern
> [  PASSED  ] 1 tests.
> ```
> `ACurveOnOneSideCountsNothing` passes against the stub, because the stub returns 0, which is that test's right answer. The build stops here, so the demo isn't rebuilt while the tests are red.

## 3. Stage 1: which curves cross the ray

### 3.1 The idea

The pixel shader decides whether a point is inside a shape the same way you would with a pencil: draw a ray from the point toward +x, and count how the outline crosses it. A crossing where the outline goes **down** counts +1; one where it goes **up** counts −1. Add them up and you have the **winding number**. It's 0 outside, and nonzero inside. For the counterclockwise triangle, a point inside sees only the right edge, which goes up: −1. A point to the left of the triangle sees the left edge going down and the right edge going up: +1 − 1 = 0. A hole is a contour going the other way, so inside a hole the two contours cancel to 0.

A quadratic curve can cross the ray 0, 1, or 2 times. Finding the crossings means solving a quadratic, which is expensive and imprecise near the edge cases. Slug first decides, from **signs alone**, which roots can count.

Move the curve so the sample point is the origin. The ray is now the positive x axis, and only the three y values matter. A quadratic Bézier stays inside the triangle of its control points. That gives three rules:

1. **The two ends are on opposite sides of the ray**: the curve crosses an odd number of times, and a quadratic can't cross 3 times, so exactly **once**. If it starts above and ends below, it goes down.
2. **The ends are on the same side and the middle point on the other**: the curve might dip across and come back, or might not reach the ray at all: **two crossings or none**. Both roots are eligible. If the curve doesn't actually reach, the two roots come out equal, and their contributions cancel exactly.
3. **All three points on one side**: the curve can't reach the ray. **No crossing.**

Slug's solver returns two roots, t1 = (b − √(b² − ac)) / a and t2 = (b + √(b² − ac)) / a (§5.1). With this form of the formula, a downward crossing is always t1, "root 1", and an upward crossing is always t2, "root 2". I checked that numerically on 100,000 random curves, and `AgreesWithAnIndependentWindingCount` below checks it on whole shapes. So each sign pattern maps to which roots count:

| y3 < 0 | y2 < 0 | y1 < 0 | Pattern | Rule | Root 1 | Root 2 |
| --- | --- | --- | --- | --- | --- | --- |
| no | no | no | 0 | all above | | |
| no | no | yes | 1 | starts below, ends above: up | | ✓ |
| no | yes | no | 2 | ends above, middle below | ✓ | ✓ |
| no | yes | yes | 3 | starts below, ends above: up | | ✓ |
| yes | no | no | 4 | starts above, ends below: down | ✓ | |
| yes | no | yes | 5 | ends below, middle above | ✓ | ✓ |
| yes | yes | no | 6 | starts above, ends below: down | ✓ | |
| yes | yes | yes | 7 | all below | | |

Read the "Root 1" column from pattern 7 down to pattern 0 as bits: 0111 0100, which is `0x74`. The "Root 2" column is 0010 1110, `0x2E`. Put root 2's byte above root 1's and you get `0x2E74`, the constant in `CalcRootCode`. Shifting it right by the pattern number moves that pattern's root 1 bit to bit 0 and its root 2 bit to bit 8; `& 0x0101` keeps those two.

The pattern itself comes from the sign bits, without a comparison. `asuint(y1) >> 31` is y1's sign bit, in bit 0. `asuint(y2) >> 30` puts y2's sign in bit 1 (and an exponent bit in bit 0, which `& 2` removes); `asuint(y3) >> 29` puts y3's sign in bit 2. A GPU runs this for every curve of every pixel, so no branches. One consequence: y = 0.0 counts as above and y = −0.0 as below. That doesn't matter, as long as the rule is the same for every curve.

### 3.2 The tests

`FollowsTheRulesForEverySignPattern`, in part 1, doesn't copy the table: it computes the answer for all 8 patterns from the three rules, so a typo in the constant and a mistake in the rules can't agree by accident. The other three tests are single cases you can check by eye.

### 3.3 The code

Replace the `slug_root_code` stub with:

```c file:slug/slug.c
// ---- Root eligibility, from the pixel shader ----

static uint32_t bits_from_float(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

uint32_t slug_root_code(float y1, float y2, float y3)
{
    uint32_t i1 = bits_from_float(y1) >> 31u;
    uint32_t i2 = bits_from_float(y2) >> 30u;
    uint32_t i3 = bits_from_float(y3) >> 29u;

    uint32_t shift = (i2 & 2u) | (i1 & ~2u);
    shift = (i3 & 4u) | (shift & ~4u);

    return (0x2E74u >> shift) & 0x0101u;
}
```

`bits_from_float` uses `memcpy`, the C99-safe way to read a float's bits; a pointer cast would break strict aliasing.

> [!success] Green
> `[  PASSED  ] 4 tests.`

## 4. Stage 2: building the textures

### 4.1 The tests

Append part 2 to `memory_test/slug_test.c`:

```c file:memory_test/slug_test.c
// ---- Building the textures ----

#define TEST_CURVE_TEXELS (SLUG_TEXTURE_WIDTH * 2)
#define TEST_BAND_TEXELS (SLUG_TEXTURE_WIDTH * 2)

static float test_curves[TEST_CURVE_TEXELS][4];
static uint16_t test_bands[TEST_BAND_TEXELS][2];

static SlugAtlas empty_atlas(void)
{
    memset(test_curves, 0, sizeof(test_curves));
    memset(test_bands, 0, sizeof(test_bands));
    SlugAtlas atlas = { .curves = test_curves, .curve_count = 0, .curve_capacity = TEST_CURVE_TEXELS, .bands = test_bands, .band_count = 0, .band_capacity = TEST_BAND_TEXELS };
    return atlas;
}

static SlugQuad line(float x1, float y1, float x2, float y2)
{
    SlugQuad q = { .p1 = { .x = x1, .y = y1 }, .p2 = { .x = x2, .y = y2 }, .p3 = { .x = x2, .y = y2 } };
    return q;
}

// The triangle from Lesson 22: A (0, 0), B (1, 0), C (0.5, 1), counterclockwise.
static uint32_t triangle(SlugQuad out[3])
{
    out[0] = line(0.0f, 0.0f, 1.0f, 0.0f);
    out[1] = line(1.0f, 0.0f, 0.5f, 1.0f);
    out[2] = line(0.5f, 1.0f, 0.0f, 0.0f);
    return 3;
}

// The unit square, counterclockwise.
static uint32_t square(SlugQuad out[4])
{
    out[0] = line(0.0f, 0.0f, 1.0f, 0.0f);
    out[1] = line(1.0f, 0.0f, 1.0f, 1.0f);
    out[2] = line(1.0f, 1.0f, 0.0f, 1.0f);
    out[3] = line(0.0f, 1.0f, 0.0f, 0.0f);
    return 4;
}

UTEST(SlugBuild, TheTriangleMatchesTheHandWrittenData)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[3];
    SlugGlyph glyph;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, triangle(quads), 1, 1, &glyph, &err), err.message);

    const float curves[4][4] = {
        { 0.0f, 0.0f, 1.0f, 0.0f },
        { 1.0f, 0.0f, 0.5f, 1.0f },
        { 0.5f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f, 0.0f },
    };
    const uint16_t bands[7][2] = { { 2, 2 }, { 3, 4 }, { 1, 0 }, { 2, 0 }, { 1, 0 }, { 2, 0 }, { 0, 0 } };
    EXPECT_EQ(4u, atlas.curve_count);
    EXPECT_EQ(7u, atlas.band_count);
    EXPECT_EQ(0, memcmp(curves, atlas.curves, sizeof(curves)));
    EXPECT_EQ(0, memcmp(bands, atlas.bands, sizeof(bands)));
}

UTEST(SlugBuild, TheVerticesMatchTheHandWrittenOnes)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[3];
    SlugGlyph glyph;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, triangle(quads), 1, 1, &glyph, &err), err.message);
    // Lesson 22's big triangle: 400 pixels per em, its em origin at (50, 100).
    const float gold[4] = { 1.0f, 0.8f, 0.2f, 1.0f };
    SlugVertex v[4];
    slug_glyph_vertices(&glyph, 50.0f, 100.0f, 400.0f, gold, v);
    // The top-right corner: em (1, 1).
    const SlugVertex expected = {
        .pos = { 450.0f, 500.0f, 1.0f, 1.0f },
        .tex = { 1.0f, 1.0f, 0.0f, 0.0f },  // glyph at texel (0, 0); one band each way
        .jac = { 1.0f / 400.0f, 0.0f, 0.0f, 1.0f / 400.0f },
        .bnd = { 1.0f, 1.0f, 0.0f, 0.0f },
        .col = { 1.0f, 0.8f, 0.2f, 1.0f },
    };
    // Compare values, not bytes: the band offset is -(0 * 1), which is -0.0f.
    const float *want = expected.pos;
    const float *got = v[2].pos;
    for (int k = 0; k < 20; ++k) {
        EXPECT_EQ(want[k], got[k]);
    }

    // Colors are stored premultiplied: half-transparent gold halves r, g, b.
    const float half_gold[4] = { 1.0f, 0.8f, 0.2f, 0.5f };
    slug_glyph_vertices(&glyph, 50.0f, 100.0f, 400.0f, half_gold, v);
    EXPECT_EQ(0.5f, v[0].col[0]);
    EXPECT_EQ(0.4f, v[0].col[1]);
    EXPECT_EQ(0.1f, v[0].col[2]);
    EXPECT_EQ(0.5f, v[0].col[3]);
}

UTEST(SlugBuild, BandsLeaveOutLinesParallelToTheirRay)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[4];
    SlugGlyph glyph;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, square(quads), 1, 1, &glyph, &err), err.message);
    // The horizontal band holds the two vertical edges, and the vertical band
    // the two horizontal ones.
    EXPECT_EQ(2u, (unsigned)atlas.bands[0][0]);
    EXPECT_EQ(2u, (unsigned)atlas.bands[1][0]);
}

UTEST(SlugBuild, ACurveNeverStraddlesTwoRows)
{
    SlugAtlas atlas = empty_atlas();
    atlas.curve_count = SLUG_TEXTURE_WIDTH - 1;  // one texel left on row 0
    SlugQuad quads[3];
    SlugGlyph glyph;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, triangle(quads), 1, 1, &glyph, &err), err.message);
    // Curve 0 skips the last texel of row 0 and starts row 1; it's the last
    // entry of the vertical band's list.
    EXPECT_EQ((uint16_t)0, atlas.bands[6][0]);
    EXPECT_EQ((uint16_t)1, atlas.bands[6][1]);
    EXPECT_EQ((uint32_t)(SLUG_TEXTURE_WIDTH + 4), atlas.curve_count);
}

UTEST(SlugBuild, AFullAtlasIsLeftUnchanged)
{
    SlugAtlas atlas = empty_atlas();
    atlas.curve_capacity = 3;  // the triangle needs 4 curve texels
    SlugQuad quads[3];
    SlugGlyph glyph;
    Error err = { 0 };
    EXPECT_FALSE(slug_add_glyph(&atlas, quads, triangle(quads), 1, 1, &glyph, &err));
    EXPECT_TRUE(strstr(err.message, "curve texture is full") != NULL);
    EXPECT_EQ(0u, atlas.curve_count);
    EXPECT_EQ(0u, atlas.band_count);

    atlas = empty_atlas();
    atlas.band_capacity = 6;  // the triangle needs 7 band texels
    EXPECT_FALSE(slug_add_glyph(&atlas, quads, triangle(quads), 1, 1, &glyph, &err));
    EXPECT_TRUE(strstr(err.message, "band texture is full") != NULL);
    EXPECT_EQ(0u, atlas.curve_count);
    EXPECT_EQ(0u, atlas.band_count);
}
```

What each test pins down:

- `TheTriangleMatchesTheHandWrittenData`: the builder reproduces Lesson 22's 4 curve texels and 7 band texels **byte for byte**. If you understood Lesson 22's tables, you already know what the builder must do.
- `TheVerticesMatchTheHandWrittenOnes`: the same for the vertices, and that colors are stored premultiplied. It uses a half-transparent color, because with alpha 1 a premultiplied and a straight color are equal and the mistake would hide.
- `BandsLeaveOutLinesParallelToTheirRay`: a square's horizontal band holds only its 2 vertical edges, and its vertical band only its 2 horizontal ones.
- `ACurveNeverStraddlesTwoRows`: with one texel left on row 0, the triangle skips it and starts row 1.
- `AFullAtlasIsLeftUnchanged`: running out of either texture fails with a message and leaves both counts where they were.

> [!failure] Red
> The five new tests fail at their first `ASSERT_TRUE_MSG`:
> ```
>   Expected : true
>     Actual : false
>    Message : slug_add_glyph: not implemented
> [  FAILED  ] SlugBuild.TheTriangleMatchesTheHandWrittenData
> ```
> `AFullAtlasIsLeftUnchanged` fails on its `strstr` checks instead, because the stub's message doesn't say what's full. The 4 root tests still pass.

### 4.2 What the builder does

`slug_add_glyph` takes a glyph's curves and its band counts, and does five things:

1. **Bounds.** The glyph's em-space box is the box around every control point. A curve stays inside its control points' triangle, so this box contains the curve; for curved edges it can be a little bigger than the outline, which costs a few pixels of empty quad and nothing else.
2. **Curves.** `write_curves` writes each curve's two texels. When a curve starts where the previous one ended, it starts *on* the previous curve's second texel, as in Lesson 22's table, so a closed contour of n curves takes n + 1 texels. Two exceptions:
   - The pixel shader reads a curve's second texel at x + 1, without wrapping to the next row. So a curve never starts in a row's last column, 4095: that texel is skipped.
   - For the same reason, a curve can't share a texel that sits in column 4095. It starts fresh on the next row instead.
3. **Bands.** For each band, `band_members` lists the curves whose extent overlaps the band, plus or minus `SLUG_BAND_EPSILON`, and sorts them by the right key, largest first. It skips lines parallel to the band's ray, using exact comparison: a horizontal line's three y values are bitwise equal, because `line()` copies them. The epsilon makes neighboring bands overlap by 1/1024 em, so a curve ending exactly on a boundary is in both even after rounding.
4. **Headers.** The headers go first, then the lists. The pixel shader adds the band index to the glyph's x location without wrapping, so all of one glyph's headers must be on one row. If they don't fit in the rest of the current row, they move to the next. Lists may wrap: the shader's `CalcBandLoc` carries x overflow into y. A header's offset is 16 bits, so a glyph's lists must start within 65,535 texels of its headers.
5. **Commit.** Only after everything fits does it advance `curve_count` and `band_count`. On failure, it may have written texels past the counts, but the counts say those texels are free, so the atlas is unchanged as far as anyone can tell.

`slug_glyph_vertices` packs one glyph's four corners, counterclockwise from the bottom left:

- `pos` is the corner placed at (x, y) with the em square scaled by `scale`, and the normal (±1, ±1), which points away from the glyph's center.
- `tex.xy` is the corner in em space. `tex.z` is the band location as bits: x in the low 16, y in the high 16. `tex.w` is the highest band index in each direction: vertical in the low 16 bits, horizontal in bits 16–23. The vertex shader masks the horizontal count with `0xFF`; Lesson 25 uses the bits above it for a flag. That's why each band count is limited to 256.
- `jac` is (1/scale, 0, 0, 1/scale): one object unit is 1/scale em in each direction, with no rotation or skew.
- `bnd` turns an em coordinate into a band index: index = em × (bands / size) − (start × bands / size).
- `col` is the color with r, g, and b multiplied by alpha.

### 4.3 The code

Replace the `slug_add_glyph` and `slug_glyph_vertices` stubs with this block. It begins with the helpers they need:

```c file:slug/slug.c
#define W SLUG_TEXTURE_WIDTH

static float min3(float a, float b, float c)
{
    float m = (a < b) ? a : b;
    return (m < c) ? m : c;
}

static float max3(float a, float b, float c)
{
    float m = (a > b) ? a : b;
    return (m > c) ? m : c;
}

static float float_from_bits(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

// ---- Building the textures ----

// Writes the curves, sharing a texel between a curve and the next one when it
// starts where the previous one ended. Fills first[i] with the index of curve
// i's first texel. Returns the new curve count, or 0 if the atlas is full.
static uint32_t write_curves(SlugAtlas *atlas, const SlugQuad *quads, uint32_t quad_count,
                             uint32_t first[])
{
    uint32_t next = atlas->curve_count;
    for (uint32_t i = 0; i < quad_count; ++i) {
        const SlugQuad *q = &quads[i];
        bool continues = (i > 0) && (q->p1.x == quads[i - 1].p3.x) && (q->p1.y == quads[i - 1].p3.y);
        uint32_t texel;
        if (continues && (((next - 1) % W) != (W - 1))) {
            // The previous curve's second texel already holds this curve's p1.
            texel = next - 1;
        } else {
            // A curve's two texels must be on the same row.
            if ((next % W) == (W - 1)) {
                next += 1;
            }
            texel = next;
        }
        if ((texel + 2) > atlas->curve_capacity) {
            return 0;
        }
        float *a = atlas->curves[texel];
        float *b = atlas->curves[texel + 1];
        a[0] = q->p1.x;
        a[1] = q->p1.y;
        a[2] = q->p2.x;
        a[3] = q->p2.y;
        b[0] = q->p3.x;
        b[1] = q->p3.y;
        b[2] = 0.0f;
        b[3] = 0.0f;
        first[i] = texel;
        next = texel + 2;
    }
    return next;
}

// Which curves a band holds, sorted by descending key. axis 1 means a
// horizontal band (a range of y), sorted by max x; axis 0 means a vertical
// band (a range of x), sorted by max y.
static uint32_t band_members(const SlugQuad *quads, uint32_t quad_count, int axis, float lo,
                             float hi, uint32_t members[])
{
    uint32_t count = 0;
    float key[SLUG_MAX_GLYPH_CURVES];
    for (uint32_t i = 0; i < quad_count; ++i) {
        const SlugQuad *q = &quads[i];
        float a1 = (axis == 1) ? q->p1.y : q->p1.x;
        float a2 = (axis == 1) ? q->p2.y : q->p2.x;
        float a3 = (axis == 1) ? q->p3.y : q->p3.x;
        // A line parallel to the ray never crosses it.
        if ((a1 == a2) && (a2 == a3)) {
            continue;
        }
        if ((min3(a1, a2, a3) > hi) || (max3(a1, a2, a3) < lo)) {
            continue;
        }
        float k = (axis == 1) ? max3(q->p1.x, q->p2.x, q->p3.x) : max3(q->p1.y, q->p2.y, q->p3.y);
        // Insertion sort, largest key first.
        uint32_t at = count;
        while ((at > 0) && (key[at - 1] < k)) {
            key[at] = key[at - 1];
            members[at] = members[at - 1];
            at -= 1;
        }
        key[at] = k;
        members[at] = i;
        count += 1;
    }
    return count;
}

bool slug_add_glyph(SlugAtlas *atlas, const SlugQuad *quads, uint32_t quad_count,
                    uint32_t h_bands, uint32_t v_bands, SlugGlyph *glyph, Error *err)
{
    if ((quad_count == 0) || (quad_count > SLUG_MAX_GLYPH_CURVES)) {
        SET_ERROR(err, "slug_add_glyph: %u curves; a glyph needs 1 to %u", quad_count,
                  SLUG_MAX_GLYPH_CURVES);
        return false;
    }
    if ((h_bands < 1) || (h_bands > 256) || (v_bands < 1) || (v_bands > 256)) {
        SET_ERROR(err, "slug_add_glyph: %u by %u bands; each count must be 1 to 256", h_bands,
                  v_bands);
        return false;
    }

    SlugGlyph g = { quads[0].p1.x, quads[0].p1.y, quads[0].p1.x, quads[0].p1.y, 0, 0,
                    (uint16_t)h_bands, (uint16_t)v_bands };
    for (uint32_t i = 0; i < quad_count; ++i) {
        const SlugQuad *q = &quads[i];
        g.x0 = fminf(g.x0, min3(q->p1.x, q->p2.x, q->p3.x));
        g.y0 = fminf(g.y0, min3(q->p1.y, q->p2.y, q->p3.y));
        g.x1 = fmaxf(g.x1, max3(q->p1.x, q->p2.x, q->p3.x));
        g.y1 = fmaxf(g.y1, max3(q->p1.y, q->p2.y, q->p3.y));
    }

    uint32_t first[SLUG_MAX_GLYPH_CURVES];
    uint32_t curve_end = write_curves(atlas, quads, quad_count, first);
    if (curve_end == 0) {
        SET_ERROR(err, "slug_add_glyph: the curve texture is full (%u texels)",
                  atlas->curve_capacity);
        return false;
    }

    // The band headers of one glyph must be on one row: the shader adds the
    // band index to the glyph's x without wrapping.
    uint32_t header = atlas->band_count;
    uint32_t header_count = h_bands + v_bands;
    if (((header % W) + header_count) > W) {
        header += W - (header % W);
    }
    uint32_t list = header + header_count;

    uint32_t members[SLUG_MAX_GLYPH_CURVES];
    for (uint32_t b = 0; b < header_count; ++b) {
        int axis = (b < h_bands) ? 1 : 0;
        uint32_t index = (axis == 1) ? b : (b - h_bands);
        float start = (axis == 1) ? g.y0 : g.x0;
        float size = (axis == 1) ? ((g.y1 - g.y0) / (float)h_bands) : ((g.x1 - g.x0) / (float)v_bands);
        float lo = (start + (size * (float)index)) - SLUG_BAND_EPSILON;
        float hi = (start + (size * (float)(index + 1))) + SLUG_BAND_EPSILON;
        uint32_t count = band_members(quads, quad_count, axis, lo, hi, members);
        if (((list + count) > atlas->band_capacity) || ((header + header_count) > atlas->band_capacity)) {
            SET_ERROR(err, "slug_add_glyph: the band texture is full (%u texels)",
                      atlas->band_capacity);
            return false;
        }
        if ((list - header) > 0xFFFFu) {
            SET_ERROR(err, "slug_add_glyph: band lists span more than 65535 texels");
            return false;
        }
        atlas->bands[header + b][0] = (uint16_t)count;
        atlas->bands[header + b][1] = (uint16_t)(list - header);
        for (uint32_t m = 0; m < count; ++m) {
            uint32_t texel = first[members[m]];
            atlas->bands[list][0] = (uint16_t)(texel % W);
            atlas->bands[list][1] = (uint16_t)(texel / W);
            list += 1;
        }
    }

    g.band_x = (uint16_t)(header % W);
    g.band_y = (uint16_t)(header / W);
    atlas->curve_count = curve_end;
    atlas->band_count = list;
    *glyph = g;
    return true;
}

void slug_glyph_vertices(const SlugGlyph *glyph, float x, float y, float scale,
                         const float color[4], SlugVertex out[4])
{
    const float corner[4][2] = {
        { glyph->x0, glyph->y0 }, { glyph->x1, glyph->y0 }, { glyph->x1, glyph->y1 }, { glyph->x0, glyph->y1 }
    };
    const float normal[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    float width = glyph->x1 - glyph->x0;
    float height = glyph->y1 - glyph->y0;
    float band_scale_x = (width > 0.0f) ? ((float)glyph->v_bands / width) : 0.0f;
    float band_scale_y = (height > 0.0f) ? ((float)glyph->h_bands / height) : 0.0f;
    uint32_t location = (uint32_t)glyph->band_x | ((uint32_t)glyph->band_y << 16);
    uint32_t maxima = ((uint32_t)glyph->v_bands - 1u) | (((uint32_t)glyph->h_bands - 1u) << 16);
    float alpha = color[3];
    for (int i = 0; i < 4; ++i) {
        out[i] = (SlugVertex){
            .pos = { x + (corner[i][0] * scale), y + (corner[i][1] * scale), normal[i][0], normal[i][1] },
            .tex = { corner[i][0], corner[i][1], float_from_bits(location), float_from_bits(maxima) },
            .jac = { 1.0f / scale, 0.0f, 0.0f, 1.0f / scale },
            .bnd = { band_scale_x, band_scale_y, -(glyph->x0 * band_scale_x), -(glyph->y0 * band_scale_y) },
            .col = { color[0] * alpha, color[1] * alpha, color[2] * alpha, alpha },
        };
    }
}
```

> [!success] Green
> `[  PASSED  ] 9 tests.`

## 5. Stage 3: coverage, the pixel shader

### 5.1 Solving for the crossings

A quadratic Bézier with points p1, p2, p3 is

```text
B(t) = (1 − t)² p1 + 2t(1 − t) p2 + t² p3
     = (p1 − 2p2 + p3) t² − 2(p1 − p2) t + p1
     = a t² − 2b t + c,   with a = p1 − 2p2 + p3, b = p1 − p2, c = p1
```

With the sample at the origin, the curve crosses the +x ray where y(t) = 0. The quadratic formula for a t² − 2b t + c = 0 gives t = (b ± √(b² − ac)) / a. `SolveHorizPoly` computes both roots, t1 with −√ and t2 with +√, then the x of the curve at each: x(t) = (a.x t − 2 b.x) t + c.x. Three details:

- **`max(..., 0)` under the square root.** A negative discriminant means the curve doesn't reach the ray. Clamping it to 0 makes t1 = t2; that only happens for pattern 2 or 5, where both roots are eligible and cancel. No branch needed.
- **A nearly straight curve.** When a.y is near 0, the formula divides by almost nothing. Then the equation is really −2b t + c = 0, so t = c / (2b). A line from P to Q, stored as { P, Q, Q }, has a = P − Q, which isn't 0 unless the line is parallel to the ray, and those are left out of the band. So this case is for curves that happen to be almost straight.
- **No check that t is in [0, 1].** The root code already said whether a root counts. A root outside [0, 1] would mean the sign pattern was different.

`SolveVertPoly` is the same with x and y swapped: where the curve crosses the +y ray.

### 5.2 From a count to a coverage

A plain winding count says inside or outside: 1 or 0, aliased. Slug turns each crossing into a **fraction**, by asking how much of the pixel the crossing is in front of.

`r` is the crossing's x, relative to the pixel's center, converted to pixels by multiplying by pixels per em. The pixel spans from −0.5 to +0.5. A ray from any point of the pixel that's left of the crossing would cross it; from a point right of it, wouldn't. So the fraction of the pixel's width that counts this crossing is `saturate(r + 0.5)`: 1 if the crossing is half a pixel or more to the right, 0 if it's half a pixel or more to the left, linear in between. That's a box filter one pixel wide, along x. `xcov` adds these fractions with the crossing's sign. Lesson 22 §5 traced it for one pixel.

One ray isn't enough. A horizontal edge never crosses a horizontal ray, so along the top and bottom edges the x ray gives a hard 0 or 1. So the shader also casts a +y ray, with its own `ycov`, and blends them. The blend favors the ray whose crossing is closest to the pixel's center: each crossing contributes a **weight**, `saturate(1 − 2|r|)`, 1 at the center and 0 half a pixel away, and each ray keeps its largest weight. `CalcCoverage` then takes

```text
max(|xcov · xwgt + ycov · ywgt| / max(xwgt + ywgt, 1/65536), min(|xcov|, |ycov|))
```

The first term is the weighted average. When no crossing is within half a pixel, both weights are 0 and the first term is 0; then the second term gives the answer, which is the plain count, 0 or 1, from whichever ray says less. The absolute values make the direction of the contour irrelevant, and the final `saturate` clamps a winding number of 2 (overlapping shapes) to full coverage. That last step is the **nonzero** fill rule. Lesson 25 adds the shader's other rule.

### 5.3 Bands and the early exit

The loops don't visit every curve. `bandIndex = clamp(int(renderCoord × bnd.xy + bnd.zw), 0, bandMax)` picks the pixel's horizontal and vertical band. The clamp handles the half-pixel border that dilation adds outside the glyph's bounds. The horizontal header is at `glyphLoc.x + bandIndex.y`, and the vertical headers follow the horizontal ones, at `glyphLoc.x + bandMax.y + 1 + bandIndex.x`.

The list is sorted by largest x, so when a curve's largest x, relative to the pixel, is more than half a pixel to the left, its crossing can contribute at most `saturate(r + 0.5)` = 0, and so can every curve after it. The loop **breaks**. On a big glyph with many bands, that's most of the list.

### 5.4 The tests

Append part 3:

```c file:memory_test/slug_test.c
// ---- Coverage ----

// A circle as 8 quadratic arcs: counterclockwise when direction is 1,
// clockwise when it is -1. Each control point is where the tangents at the
// arc's two ends meet.
static uint32_t circle(SlugQuad out[8], float cx, float cy, float r, float direction)
{
    const float step = direction * (3.14159265f / 4.0f);
    const float reach = r / cosf(3.14159265f / 8.0f);
    for (int i = 0; i < 8; ++i) {
        float a0 = step * (float)i;
        float a1 = step * (float)(i + 1);
        float am = (a0 + a1) * 0.5f;
        out[i].p1 = (SlugPoint){ .x = cx + (r * cosf(a0)), .y = cy + (r * sinf(a0)) };
        out[i].p2 = (SlugPoint){ .x = cx + (reach * cosf(am)), .y = cy + (reach * sinf(am)) };
        out[i].p3 = (SlugPoint){ .x = cx + (r * cosf(a1)), .y = cy + (r * sinf(a1)) };
    }
    // Close the contour exactly: the last arc ends where the first starts.
    out[7].p3 = out[0].p1;
    return 8;
}

// A ring: the outer circle counterclockwise, the hole clockwise.
static uint32_t ring(SlugQuad out[16])
{
    circle(&out[0], 0.5f, 0.5f, 0.5f, 1.0f);
    circle(&out[8], 0.5f, 0.5f, 0.25f, -1.0f);
    return 16;
}

static const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

// Coverage at em-space (x, y) with ppem pixels per em, the way the GPU sees
// one glyph: through its vertex data.
static float coverage(const SlugAtlas *atlas, const SlugGlyph *glyph, float x, float y, float ppem)
{
    SlugVertex v[4];
    slug_glyph_vertices(glyph, 0.0f, 0.0f, ppem, white, v);
    return slug_coverage(atlas, &v[0], x, y, ppem, ppem);
}

UTEST(SlugCoverage, InsideIsOneAndOutsideIsZero)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[3];
    SlugGlyph glyph;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, triangle(quads), 1, 1, &glyph, &err), err.message);
    EXPECT_EQ(1.0f, coverage(&atlas, &glyph, 0.5f, 0.3f, 100.0f));
    EXPECT_EQ(0.0f, coverage(&atlas, &glyph, 0.1f, 0.8f, 100.0f));
    EXPECT_EQ(0.0f, coverage(&atlas, &glyph, 1.5f, 0.5f, 100.0f));
}

UTEST(SlugCoverage, CoverageRampsAcrossAnEdge)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[4];
    SlugGlyph glyph;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, square(quads), 1, 1, &glyph, &err), err.message);
    // At 100 pixels per em, a pixel is 0.01 em wide. Walk a pixel center
    // across the left edge, x = 0, in quarter pixels.
    EXPECT_NEAR(0.0f, coverage(&atlas, &glyph, -0.005f, 0.5f, 100.0f), 1e-4f);
    EXPECT_NEAR(0.25f, coverage(&atlas, &glyph, -0.0025f, 0.5f, 100.0f), 1e-4f);
    EXPECT_NEAR(0.5f, coverage(&atlas, &glyph, 0.0f, 0.5f, 100.0f), 1e-4f);
    EXPECT_NEAR(0.75f, coverage(&atlas, &glyph, 0.0025f, 0.5f, 100.0f), 1e-4f);
    EXPECT_NEAR(1.0f, coverage(&atlas, &glyph, 0.005f, 0.5f, 100.0f), 1e-4f);
}

UTEST(SlugCoverage, AHoleIsNotCovered)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[16];
    SlugGlyph glyph;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, ring(quads), 1, 1, &glyph, &err), err.message);
    EXPECT_EQ(0.0f, coverage(&atlas, &glyph, 0.5f, 0.5f, 100.0f));
    EXPECT_EQ(1.0f, coverage(&atlas, &glyph, 0.5f, 0.875f, 100.0f));
    EXPECT_EQ(1.0f, coverage(&atlas, &glyph, 0.125f, 0.5f, 100.0f));
}

UTEST(SlugCoverage, MoreBandsGiveTheSameCoverage)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[16];
    SlugGlyph one;
    SlugGlyph many;
    Error err = { 0 };
    ring(quads);
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, 16, 1, 1, &one, &err), err.message);
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, 16, 8, 8, &many, &err), err.message);
    for (int j = 0; j < 64; ++j) {
        for (int i = 0; i < 64; ++i) {
            float x = ((float)i + 0.5f) / 64.0f;
            float y = ((float)j + 0.5f) / 64.0f;
            ASSERT_NEAR(coverage(&atlas, &one, x, y, 64.0f), coverage(&atlas, &many, x, y, 64.0f), 1e-5f);
        }
    }
}

// ---- Against independent answers ----

// The reference answers below follow each curve as this many straight
// segments: close enough at these sizes, and fast enough to run on every save.
#define SEGMENTS 64

static uint32_t rng = 12345u;

static float random_unit(void)
{
    rng = (rng * 1664525u) + 1013904223u;
    return (float)(rng >> 8) / 16777216.0f;
}

// Nonzero winding number of the curves around (x, y), by flattening each
// curve into SEGMENTS line segments and counting signed crossings of the ray +x.
static int flattened_winding(const SlugQuad *quads, uint32_t count, float x, float y)
{
    int winding = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const SlugQuad *q = &quads[i];
        float px = q->p1.x;
        float py = q->p1.y;
        for (int s = 1; s <= SEGMENTS; ++s) {
            float t = (float)s / (float)SEGMENTS;
            float u = 1.0f - t;
            float nx = ((u * u) * q->p1.x) + ((2.0f * u * t) * q->p2.x) + ((t * t) * q->p3.x);
            float ny = ((u * u) * q->p1.y) + ((2.0f * u * t) * q->p2.y) + ((t * t) * q->p3.y);
            if ((py <= y) != (ny <= y)) {
                float cx = px + (((y - py) / (ny - py)) * (nx - px));
                if (cx > x) {
                    winding += (ny > py) ? 1 : -1;
                }
            }
            px = nx;
            py = ny;
        }
    }
    return winding;
}

// The distance from (x, y) to the nearest curve, through the same
// SEGMENTS segments per curve.
static float distance_to_curves(const SlugQuad *quads, uint32_t count, float x, float y)
{
    float best = 1e30f;
    for (uint32_t i = 0; i < count; ++i) {
        const SlugQuad *q = &quads[i];
        float px = q->p1.x;
        float py = q->p1.y;
        for (int s = 1; s <= SEGMENTS; ++s) {
            float t = (float)s / (float)SEGMENTS;
            float u = 1.0f - t;
            float nx = ((u * u) * q->p1.x) + ((2.0f * u * t) * q->p2.x) + ((t * t) * q->p3.x);
            float ny = ((u * u) * q->p1.y) + ((2.0f * u * t) * q->p2.y) + ((t * t) * q->p3.y);
            float dx = nx - px;
            float dy = ny - py;
            float length2 = (dx * dx) + (dy * dy);
            float k = (length2 > 0.0f) ? ((((x - px) * dx) + ((y - py) * dy)) / length2) : 0.0f;
            k = (k < 0.0f) ? 0.0f : ((k > 1.0f) ? 1.0f : k);
            float ex = (px + (k * dx)) - x;
            float ey = (py + (k * dy)) - y;
            float d = sqrtf((ex * ex) + (ey * ey));
            best = (d < best) ? d : best;
            px = nx;
            py = ny;
        }
    }
    return best;
}

// A random star-shaped contour around (0.5, 0.5): no two curves cross.
static uint32_t random_star(SlugQuad out[12])
{
    uint32_t n = 5 + (uint32_t)(random_unit() * 8.0f);
    float r[12];
    for (uint32_t i = 0; i < n; ++i) {
        r[i] = 0.2f + (random_unit() * 0.3f);
    }
    for (uint32_t i = 0; i < n; ++i) {
        float a0 = (6.2831853f * (float)i) / (float)n;
        float a1 = (6.2831853f * (float)(i + 1)) / (float)n;
        float am = (a0 + a1) * 0.5f;
        float rm = 0.1f + (random_unit() * 0.45f);
        float r1 = r[(i + 1) % n];
        out[i].p1 = (SlugPoint){ .x = 0.5f + (r[i] * cosf(a0)), .y = 0.5f + (r[i] * sinf(a0)) };
        out[i].p2 = (SlugPoint){ .x = 0.5f + (rm * cosf(am)), .y = 0.5f + (rm * sinf(am)) };
        out[i].p3 = (SlugPoint){ .x = 0.5f + (r1 * cosf(a1)), .y = 0.5f + (r1 * sinf(a1)) };
    }
    out[n - 1].p3 = out[0].p1;
    return n;
}

UTEST(SlugCoverage, AgreesWithAnIndependentWindingCount)
{
    rng = 12345u;
    for (int shape = 0; shape < 50; ++shape) {
        SlugAtlas atlas = empty_atlas();
        SlugQuad quads[12];
        uint32_t count = random_star(quads);
        SlugGlyph glyph;
        Error err = { 0 };
        ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, count, 4, 4, &glyph, &err), err.message);
        for (int sample = 0; sample < 200; ++sample) {
            float x = random_unit();
            float y = random_unit();
            // At 1,000 pixels per em a pixel is 0.001 em wide. Away from
            // the edges' pixels, coverage is exactly 0 or 1.
            if (distance_to_curves(quads, count, x, y) < 0.002f) {
                continue;
            }
            float expected = (flattened_winding(quads, count, x, y) != 0) ? 1.0f : 0.0f;
            ASSERT_EQ(expected, coverage(&atlas, &glyph, x, y, 1000.0f));
        }
    }
}

UTEST(SlugCoverage, IsCloseToASupersampledRasterizer)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[16];
    SlugGlyph glyph;
    Error err = { 0 };
    ring(quads);
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, 16, 4, 4, &glyph, &err), err.message);

    // The ring drawn 24 pixels tall: compare every pixel with the fraction
    // of an 8 x 8 grid of subsamples inside it.
    const int ppem = 24;
    float worst = 0.0f;
    float total = 0.0f;
    for (int j = -2; j < ppem + 2; ++j) {
        for (int i = -2; i < ppem + 2; ++i) {
            int inside = 0;
            for (int sj = 0; sj < 8; ++sj) {
                for (int si = 0; si < 8; ++si) {
                    float x = ((float)i + (((float)si + 0.5f) / 8.0f)) / (float)ppem;
                    float y = ((float)j + (((float)sj + 0.5f) / 8.0f)) / (float)ppem;
                    inside += (flattened_winding(quads, 16, x, y) != 0) ? 1 : 0;
                }
            }
            float expected = (float)inside / 64.0f;
            float actual = coverage(&atlas, &glyph, ((float)i + 0.5f) / (float)ppem, ((float)j + 0.5f) / (float)ppem, (float)ppem);
            float error = fabsf(expected - actual);
            worst = (error > worst) ? error : worst;
            total += error;
        }
    }
    float mean = total / (float)((ppem + 4) * (ppem + 4));
    printf("  ring at %d px: worst pixel off by %.3f, mean %.4f\n", ppem, (double)worst, (double)mean);
    EXPECT_LT(worst, 0.2f);
    EXPECT_LT(mean, 0.01f);
}
```

The first four tests check what you can work out by hand: inside is 1, outside is 0, coverage ramps 0, ¼, ½, ¾, 1 across an edge in quarter-pixel steps, a ring's hole is empty, and 8 × 8 bands give the same coverage as 1 × 1 at every one of 4,096 samples.

The last two check coverage against answers computed a **different** way, so a mistake shared by the builder and the port can't hide:

- `AgreesWithAnIndependentWindingCount` makes 50 random star-shaped contours, flattens each curve into 64 straight segments, and counts signed crossings the textbook way. At 1,000 pixels per em, every sample more than two pixels from an edge must be exactly 0 or 1 and must match the count. Samples near an edge are skipped, because there partial coverage is correct.
- `IsCloseToASupersampledRasterizer` draws the ring 24 pixels tall, and for every pixel compares Slug's coverage with the fraction of an 8 × 8 grid of points inside the flattened ring. Slug's box filter is not the same as 64 point samples, so the answers differ a little; the test allows 0.2 at the worst pixel and 0.01 on average.

> [!failure] Red
> ```
> memory_test\slug_test.c:244: Failure (Expected == Actual)
> [  FAILED  ] SlugCoverage.InsideIsOneAndOutsideIsZero
>   Expected : 0.250000
>     Actual : 0.000000
> ...
> [  FAILED  ] SlugCoverage.CoverageRampsAcrossAnEdge
> [  FAILED  ] SlugCoverage.AHoleIsNotCovered
> [  FAILED  ] SlugCoverage.AgreesWithAnIndependentWindingCount
>   ring at 24 px: worst pixel off by 1.000, mean 0.4345
> [  FAILED  ] SlugCoverage.IsCloseToASupersampledRasterizer
> [  PASSED  ] 10 tests.
> ```
> `MoreBandsGiveTheSameCoverage` passes against the stub, because 0 equals 0. It only means something once the others pass.

### 5.5 The code

Replace the `slug_coverage` stub with:

```c file:slug/slug.c
// ---- Coverage: the rest of the pixel shader, ported line for line ----

static float saturate(float v)
{
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

typedef struct Float2 {
    float x, y;
} Float2;

typedef struct Float4 {
    float x, y, z, w;
} Float4;

// Solve for the values of t where the curve crosses y = 0, and return the x
// coordinates there. p12 holds p1 (xy) and p2 (zw), relative to the sample.
static Float2 solve_horiz_poly(Float4 p12, Float2 p3)
{
    Float2 a = { .x = (p12.x - (p12.z * 2.0f)) + p3.x, .y = (p12.y - (p12.w * 2.0f)) + p3.y };
    Float2 b = { .x = p12.x - p12.z, .y = p12.y - p12.w };
    float ra = 1.0f / a.y;
    float rb = 0.5f / b.y;

    float d = sqrtf(fmaxf((b.y * b.y) - (a.y * p12.y), 0.0f));
    float t1 = (b.y - d) * ra;
    float t2 = (b.y + d) * ra;

    // If the polynomial is nearly linear, then solve -2b t + c = 0.
    if (fabsf(a.y) < (1.0f / 65536.0f)) {
        t1 = p12.y * rb;
        t2 = t1;
    }

    Float2 r = { .x = (((a.x * t1) - (b.x * 2.0f)) * t1) + p12.x, .y = (((a.x * t2) - (b.x * 2.0f)) * t2) + p12.x };
    return r;
}

// The same with x and y swapped: where the curve crosses x = 0.
static Float2 solve_vert_poly(Float4 p12, Float2 p3)
{
    Float2 a = { .x = (p12.x - (p12.z * 2.0f)) + p3.x, .y = (p12.y - (p12.w * 2.0f)) + p3.y };
    Float2 b = { .x = p12.x - p12.z, .y = p12.y - p12.w };
    float ra = 1.0f / a.x;
    float rb = 0.5f / b.x;

    float d = sqrtf(fmaxf((b.x * b.x) - (a.x * p12.x), 0.0f));
    float t1 = (b.x - d) * ra;
    float t2 = (b.x + d) * ra;

    if (fabsf(a.x) < (1.0f / 65536.0f)) {
        t1 = p12.x * rb;
        t2 = t1;
    }

    Float2 r = { .x = (((a.y * t1) - (b.y * 2.0f)) * t1) + p12.y, .y = (((a.y * t2) - (b.y * 2.0f)) * t2) + p12.y };
    return r;
}

// TexelLoad2D on the band texture.
static const uint16_t *band_texel(const SlugAtlas *atlas, int x, int y)
{
    return atlas->bands[((uint32_t)y * W) + (uint32_t)x];
}

// Both TexelLoad2D calls on the curve texture, made relative to the sample.
static void load_curve(const SlugAtlas *atlas, const uint16_t *entry, Float2 sample, Float4 *p12, Float2 *p3)
{
    const float *t0 = atlas->curves[((uint32_t)entry[1] * W) + entry[0]];
    const float *t1 = atlas->curves[((uint32_t)entry[1] * W) + entry[0] + 1u];
    *p12 = (Float4){ .x = t0[0] - sample.x, .y = t0[1] - sample.y, .z = t0[2] - sample.x, .w = t0[3] - sample.y };
    *p3 = (Float2){ .x = t1[0] - sample.x, .y = t1[1] - sample.y };
}

static void calc_band_loc(int glyph_x, int glyph_y, uint32_t offset, int *x, int *y)
{
    int band_x = glyph_x + (int)offset;
    *y = glyph_y + (band_x >> 12);
    *x = band_x & ((1 << 12) - 1);
}

static float calc_coverage(float xcov, float ycov, float xwgt, float ywgt)
{
    float coverage = fmaxf(fabsf((xcov * xwgt) + (ycov * ywgt)) / fmaxf(xwgt + ywgt, 1.0f / 65536.0f),
                           fminf(fabsf(xcov), fabsf(ycov)));
    // The nonzero fill rule. Lesson 25 adds the shader's even-odd branch.
    return saturate(coverage);
}

static int clamp_int(int v, int lo, int hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

float slug_coverage(const SlugAtlas *atlas, const SlugVertex *vertex, float x, float y,
                    float pixels_per_em_x, float pixels_per_em_y)
{
    // SlugUnpack, from the vertex shader: the values that are constant over a glyph.
    uint32_t gx = bits_from_float(vertex->tex[2]);
    uint32_t gy = bits_from_float(vertex->tex[3]);
    int glyph_x = (int)(gx & 0xFFFFu);
    int glyph_y = (int)(gx >> 16);
    int band_max_x = (int)(gy & 0xFFFFu);
    int band_max_y = (int)(gy >> 16) & 0x00FF;
    const float *band_transform = vertex->bnd;

    Float2 sample = { .x = x, .y = y };

    int band_index_x = clamp_int((int)((x * band_transform[0]) + band_transform[2]), 0, band_max_x);
    int band_index_y = clamp_int((int)((y * band_transform[1]) + band_transform[3]), 0, band_max_y);

    float xcov = 0.0f;
    float xwgt = 0.0f;

    const uint16_t *hband = band_texel(atlas, glyph_x + band_index_y, glyph_y);
    int hband_x;
    int hband_y;
    calc_band_loc(glyph_x, glyph_y, hband[1], &hband_x, &hband_y);

    for (int curve = 0; curve < (int)hband[0]; ++curve) {
        Float4 p12;
        Float2 p3;
        load_curve(atlas, band_texel(atlas, hband_x + curve, hband_y), sample, &p12, &p3);

        if ((max3(p12.x, p12.z, p3.x) * pixels_per_em_x) < -0.5f) {
            break;
        }

        uint32_t code = slug_root_code(p12.y, p12.w, p3.y);
        if (code != 0u) {
            Float2 r = solve_horiz_poly(p12, p3);
            r.x *= pixels_per_em_x;
            r.y *= pixels_per_em_x;

            if ((code & 1u) != 0u) {
                xcov += saturate(r.x + 0.5f);
                xwgt = fmaxf(xwgt, saturate(1.0f - (fabsf(r.x) * 2.0f)));
            }
            if (code > 1u) {
                xcov -= saturate(r.y + 0.5f);
                xwgt = fmaxf(xwgt, saturate(1.0f - (fabsf(r.y) * 2.0f)));
            }
        }
    }

    float ycov = 0.0f;
    float ywgt = 0.0f;

    const uint16_t *vband = band_texel(atlas, glyph_x + band_max_y + 1 + band_index_x, glyph_y);
    int vband_x;
    int vband_y;
    calc_band_loc(glyph_x, glyph_y, vband[1], &vband_x, &vband_y);

    for (int curve = 0; curve < (int)vband[0]; ++curve) {
        Float4 p12;
        Float2 p3;
        load_curve(atlas, band_texel(atlas, vband_x + curve, vband_y), sample, &p12, &p3);

        if ((max3(p12.y, p12.w, p3.y) * pixels_per_em_y) < -0.5f) {
            break;
        }

        uint32_t code = slug_root_code(p12.x, p12.z, p3.x);
        if (code != 0u) {
            Float2 r = solve_vert_poly(p12, p3);
            r.x *= pixels_per_em_y;
            r.y *= pixels_per_em_y;

            if ((code & 1u) != 0u) {
                ycov -= saturate(r.x + 0.5f);
                ywgt = fmaxf(ywgt, saturate(1.0f - (fabsf(r.x) * 2.0f)));
            }
            if (code > 1u) {
                ycov += saturate(r.y + 0.5f);
                ywgt = fmaxf(ywgt, saturate(1.0f - (fabsf(r.y) * 2.0f)));
            }
        }
    }

    return calc_coverage(xcov, ycov, xwgt, ywgt);
}
```

Put `SlugPixelShader.hlsl` beside it and compare: `slug_coverage` is `SlugRender` with `TexelLoad2D` spelled out, and with the vertex shader's unpacking (`SlugUnpack`) at the top.

> [!success] Green
> ```
>   ring at 24 px: worst pixel off by 0.094, mean 0.0041
> [  PASSED  ] 15 tests.
> ```
> The supersampled comparison takes about 0.3 s in a debug build, most of the test run.

## 6. Stage 4: dilation

### 6.1 Why the quad grows

The GPU runs the pixel shader only for pixels whose **centers** are inside the quad. A pixel whose center is just outside the glyph's box can still be partly covered, by up to half a pixel. If the quad were exactly the glyph's box, those pixels would never run and the edge would be cut hard. So the vertex shader moves each corner outward along its normal by just enough to add half a pixel on every side, and moves the em-space coordinate by the matching amount, using the inverse Jacobian, so the pixel shader still knows where in the glyph each pixel is.

How far is "half a pixel" depends on the matrix and the viewport, and under perspective it differs per corner. `SlugDilate` computes it each frame from the matrix's rows 0, 1, and 3 and the viewport size. For this track's pixel-space matrix, row 3 is (0, 0, 0, 1), so s = 1 and t = 0. Then u = 2 n.x and v = 2 n.y, with n the normalized normal, so u² + v² = 4, and

```text
factor = s² (s t + √(u² + v²)) / ((u² + v²) − (s t)²) = (0 + 2) / 4 = 0.5
```

The corner moves by the normal (±1, ±1) times 0.5: half a pixel in x and half in y, which moves each edge out by half a pixel. With a perspective camera, s and t account for the divide by w; that case comes with the 3D camera and isn't tested here.

### 6.2 The test and the code

Append part 4:

```c file:memory_test/slug_test.c
// ---- Dilation ----

UTEST(SlugDilate, MovesEachCornerOutByHalfAPixel)
{
    SlugAtlas atlas = empty_atlas();
    SlugQuad quads[4];
    SlugGlyph glyph;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_add_glyph(&atlas, quads, square(quads), 1, 1, &glyph, &err), err.message);
    SlugVertex v[4];
    slug_glyph_vertices(&glyph, 10.0f, 20.0f, 100.0f, white, v);
    // The pixel-space matrix from Lesson 22, for an 800 x 600 window.
    const float matrix[4][4] = {
        { 2.0f / 800.0f, 0.0f, 0.0f, -1.0f },
        { 0.0f, 2.0f / 600.0f, 0.0f, -1.0f },
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f, 1.0f },
    };
    float pos[2];
    float tex[2];
    slug_dilate(&v[0], matrix, 800.0f, 600.0f, pos, tex);
    EXPECT_NEAR(9.5f, pos[0], 1e-4f);
    EXPECT_NEAR(19.5f, pos[1], 1e-4f);
    EXPECT_NEAR(-0.005f, tex[0], 1e-6f);
    EXPECT_NEAR(-0.005f, tex[1], 1e-6f);
    slug_dilate(&v[2], matrix, 800.0f, 600.0f, pos, tex);
    EXPECT_NEAR(110.5f, pos[0], 1e-4f);
    EXPECT_NEAR(120.5f, pos[1], 1e-4f);
}
```

> [!failure] Red
> ```
>   Expected : 9.500000
>     Actual : 0.000000
> ...
> [  FAILED  ] SlugDilate.MovesEachCornerOutByHalfAPixel
> [  PASSED  ] 15 tests.
> ```

Replace the `slug_dilate` stub with:

```c file:slug/slug.c
// ---- The vertex shader's dilation, ported line for line ----

static float dot2(float ax, float ay, float bx, float by)
{
    return (ax * bx) + (ay * by);
}

void slug_dilate(const SlugVertex *vertex, const float m[4][4], float viewport_width,
                 float viewport_height, float moved_pos[2], float moved_tex[2])
{
    const float *pos = vertex->pos;
    float length = sqrtf(dot2(pos[2], pos[3], pos[2], pos[3]));
    float n[2] = { pos[2] / length, pos[3] / length };
    float s = dot2(m[3][0], m[3][1], pos[0], pos[1]) + m[3][3];
    float t = dot2(m[3][0], m[3][1], n[0], n[1]);

    float u = ((s * dot2(m[0][0], m[0][1], n[0], n[1])) - (t * (dot2(m[0][0], m[0][1], pos[0], pos[1]) + m[0][3]))) * viewport_width;
    float v = ((s * dot2(m[1][0], m[1][1], n[0], n[1])) - (t * (dot2(m[1][0], m[1][1], pos[0], pos[1]) + m[1][3]))) * viewport_height;

    float s2 = s * s;
    float st = s * t;
    float uv = (u * u) + (v * v);
    float factor = (s2 * (st + sqrtf(uv))) / (uv - (st * st));
    float d[2] = { pos[2] * factor, pos[3] * factor };

    moved_pos[0] = pos[0] + d[0];
    moved_pos[1] = pos[1] + d[1];
    moved_tex[0] = vertex->tex[0] + dot2(d[0], d[1], vertex->jac[0], vertex->jac[1]);
    moved_tex[1] = vertex->tex[1] + dot2(d[0], d[1], vertex->jac[2], vertex->jac[3]);
}
```

> [!success] Green
> `[  PASSED  ] 16 tests.` `slug.c` is now the four blocks in the order of the stubs they replaced. Every stage compiled without warnings under MSVC `/W4` and clang `-Wall -Wextra`.

## 7. What each test guards

A test suite is only as good as the mistakes it catches. I broke the code ten ways, one at a time, and ran the 16 tests:

| Mistake | Tests that fail |
| --- | --- |
| `0x2E74` becomes `0x2E75` | 6: `ACurveOnOneSideCountsNothing`, `FollowsTheRulesForEverySignPattern`, and four coverage tests |
| bands sorted smallest first | 8: the hand-written data, the row test, and every coverage test |
| parallel lines kept in bands | 3: the hand-written data, `BandsLeaveOutLinesParallelToTheirRay`, the row test |
| no texel sharing | 2: the hand-written data, the row test |
| no skip at column 4095 | 1: `ACurveNeverStraddlesTwoRows` |
| counts advanced before the band check | 1: `AFullAtlasIsLeftUnchanged` |
| color not premultiplied | 1: `TheVerticesMatchTheHandWrittenOnes` |
| x weight always 0 | 1: `CoverageRampsAcrossAnEdge` |
| no band epsilon | **none** |
| no early `break` in the x loop | **none** |

The last two are honest gaps. The `break` is only a speedup: without it, the remaining curves add `saturate(r + 0.5)` = 0, so the answers are the same and only slower. The epsilon guards against rounding that puts a curve's end a hair outside a band it touches; none of these shapes has a curve ending exactly on a band boundary at a value that rounds badly. Both are in the reference implementation's design, so keep them.

## 8. The demo uses the builder

Now replace Lesson 22's hand-written arrays with the builder, and add a shape you couldn't comfortably write by hand: a ring, an outer circle counterclockwise and a hole clockwise, 8 quadratic arcs each.

In `slug/slug_demo.c`:

1. Change the first comment line to describe Lesson 23, and add `#include <math.h>` with the other standard headers.
2. Delete `SLUG_TEXTURE_WIDTH`, both hand-written arrays, the `SlugVertex` struct, `float_from_bits`, and `triangle_quad`. `slug.h` now provides the first and the third, and `slug.c` the rest. Put this where the arrays were:

```c file:slug/slug_demo.c
#include "slug.h"

#define CURVE_TEXELS SLUG_TEXTURE_WIDTH
#define BAND_TEXELS SLUG_TEXTURE_WIDTH

static float curve_texels[CURVE_TEXELS][4];
static uint16_t band_texels[BAND_TEXELS][2];
```

3. Where `float_from_bits` and `triangle_quad` were, add the shapes:

```c file:slug/slug_demo.c
static SlugQuad line(float x1, float y1, float x2, float y2)
{
    SlugQuad q = { .p1 = { .x = x1, .y = y1 }, .p2 = { .x = x2, .y = y2 }, .p3 = { .x = x2, .y = y2 } };
    return q;
}

// A circle as 8 quadratic arcs, counterclockwise when direction is 1 and
// clockwise when it is -1.
static void circle(SlugQuad out[8], float cx, float cy, float r, float direction)
{
    const float step = direction * (3.14159265f / 4.0f);
    const float reach = r / cosf(3.14159265f / 8.0f);
    for (int i = 0; i < 8; ++i) {
        float a0 = step * (float)i;
        float a1 = step * (float)(i + 1);
        float am = (a0 + a1) * 0.5f;
        out[i].p1 = (SlugPoint){ .x = cx + (r * cosf(a0)), .y = cy + (r * sinf(a0)) };
        out[i].p2 = (SlugPoint){ .x = cx + (reach * cosf(am)), .y = cy + (reach * sinf(am)) };
        out[i].p3 = (SlugPoint){ .x = cx + (r * cosf(a1)), .y = cy + (r * sinf(a1)) };
    }
    out[7].p3 = out[0].p1;
}
```

Each arc's control point is where the tangents at its two ends meet: at the middle angle, at distance r / cos(22.5°). A quadratic arc isn't exactly a circle: over 45° it bulges out by up to 0.31% of the radius, which is 0.38 pixels on the 240-pixel ring's outer edge.

4. Change `GLYPH_COUNT` to 4.
5. In `init`, replace the three `triangle_quad` calls, and the `SlugVertex vertices[...]` line above them, with:

```c file:slug/slug_demo.c
    SlugAtlas atlas = { .curves = curve_texels, .curve_count = 0, .curve_capacity = CURVE_TEXELS, .bands = band_texels, .band_count = 0, .band_capacity = BAND_TEXELS };
    Error err = { 0 };
    SlugQuad triangle[3] = {
        line(0.0f, 0.0f, 1.0f, 0.0f),
        line(1.0f, 0.0f, 0.5f, 1.0f),
        line(0.5f, 1.0f, 0.0f, 0.0f),
    };
    SlugQuad ring[16];
    circle(&ring[0], 0.5f, 0.5f, 0.5f, 1.0f);
    circle(&ring[8], 0.5f, 0.5f, 0.25f, -1.0f);
    SlugGlyph triangle_glyph;
    SlugGlyph ring_glyph;
    if (!slug_add_glyph(&atlas, triangle, 3, 1, 1, &triangle_glyph, &err) ||
        !slug_add_glyph(&atlas, ring, 16, 4, 4, &ring_glyph, &err)) {
        printf("slug_demo: %s\n", err.message);
        sapp_quit();
        return;
    }

    const float gold[4] = { 1.0f, 0.8f, 0.2f, 1.0f };
    const float blue[4] = { 0.4f, 0.7f, 1.0f, 1.0f };
    SlugVertex vertices[GLYPH_COUNT * 4];
    slug_glyph_vertices(&triangle_glyph, 50.0f, 100.0f, 400.0f, gold, &vertices[0]);
    slug_glyph_vertices(&ring_glyph, 480.0f, 260.0f, 240.0f, blue, &vertices[4]);
    slug_glyph_vertices(&ring_glyph, 480.0f, 160.0f, 64.0f, blue, &vertices[8]);
    slug_glyph_vertices(&ring_glyph, 560.0f, 160.0f, 16.0f, blue, &vertices[12]);
```

The ring gets 4 × 4 bands: 16 curves split four ways in each direction. The textures are still one row each, so the image code stays as it was.

> [!success] Green
> Save: `[  PASSED  ] 16 tests.`, then the demo builds. Run `out\slug_demo.exe`: the gold triangle as before, and three light-blue rings with dark holes. The big one is 240 pixels across with its lower-left corner at (480, 260), the middle one is 64 pixels, and the small one is 16 pixels, with an 8-pixel hole you can still see.

If a glyph doesn't fit, the demo prints `slug_demo: slug_add_glyph: the curve texture is full (4096 texels)` (or the band texture) and closes.

## Predict, then check

1. Make the hole counterclockwise too (`direction` 1.0 for both circles). What's the winding number inside the hole? What does the nonzero rule draw there?
2. `MoreBandsGiveTheSameCoverage` uses 8 × 8 bands for 16 curves. How many curves does the busiest horizontal band hold? Work it out from the ring's shape, then print `atlas.bands[...]` in a test to check.
3. Remove the skip-at-column-4095 rule and run only the demo, not the tests. Does anything look wrong? Why is this a mistake that only a test finds?

## What you proved

**Tested in this lesson:** the builder reproduces Lesson 22's data exactly; the C port of the pixel shader agrees with a winding count on 50 random shapes and with an 8 × 8 supersampled rasterizer within 0.094 per pixel; dilation adds half a pixel for the pixel-space matrix; and a failed glyph leaves the atlas unchanged.

**What I verified, and what I didn't:** I ran all eight checkpoints (red and green for each stage) by assembling `slug.c` from exactly the blocks above, with MSVC `/std:c11 /W4` and clang `-std=c99 -Wall -Wextra`: no warnings at any stage, and the assembled file is byte for byte the one the demo was built with. The red outputs are copied from those runs. The mutation table comes from running the 16 tests against each change. I built and ran the demo and checked the screenshot. Dilation under a perspective matrix was not tested, and the predictions were not run.

## Sources and further reading

- Eric Lengyel, ["GPU-Centered Font Rendering Directly from Glyph Outlines"](https://jcgt.org/published/0006/02/02/), *JCGT* 6(2), 2017: the root eligibility table, the coverage and weights, and the bands, with the reasoning behind each. It describes the 2017 version; its band split and supersampling were later removed.
- Eric Lengyel, ["A Decade of Slug"](https://terathon.com/blog/decade-slug.html), 2026: dynamic dilation, which replaced the paper's fixed dilation.
- Eric Lengyel, [Slug reference shaders](https://github.com/EricLengyel/Slug): `CalcRootCode`, `SolveHorizPoly`, `CalcCoverage`, and `SlugDilate` are the functions ported here.
