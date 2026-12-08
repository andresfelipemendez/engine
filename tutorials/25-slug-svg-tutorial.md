# 25 · SVG icons with Slug

> [!info] What you'll accomplish
> 🎨 **Fill** with the even-odd rule as well as nonzero, chosen per glyph by a flag the reference shader already reads.
>
> 〰️ **Convert** cubic curves to quadratic ones within a tolerance you choose, with the error bound worked out and tested.
>
> 🪐 **Bake** an SVG icon with nanosvg into colored layers, one Slug glyph per shape, and draw it at 220, 64, 24, and 12 pixels.

**Prerequisites.** Lesson [24](24-slug-text-tutorial.md): text on screen and 22 passing Slug tests (Lesson 23 §2 explains the count).

## Where this fits

An icon is a glyph with colors. An SVG file is a list of **shapes**, each with an outline and a fill color, painted in order, each over the ones before. So an icon becomes a list of **layers**: one Slug glyph per shape, drawn in the same order with the same blending you already have. Two things are new compared with a font:

- SVG outlines use **cubic** Bézier curves, and Slug draws only quadratic ones.
- SVG has two fill rules, `nonzero` and `evenodd`. Fonts only need nonzero.

| File | What changes | Compiled into |
| --- | --- | --- |
| `third_party/nanosvg/nanosvg.h`, `LICENSE.txt` | downloaded | |
| `slug/slug.h`, `slug/slug.c` | a per-glyph even-odd flag | tests, demo |
| `slug/slug_svg.h`, `slug/slug_svg.c` | new: cubic to quadratic, bake an SVG, lay out an icon | tests, demo |
| `memory_test/slug_svg_test.c` | new: 7 tests | tests |
| `assets/icons/planet.svg` | new: a test icon | read by the tests and the demo |
| `slug/slug_demo.c` | compiles the shader with even-odd; draws the icon | demo |
| `build.c` | the new files | |

## 1. Vendor nanosvg

nanosvg, by Mikko Mononen, under the zlib license, is a single-header SVG parser. It reads paths, basic shapes, transforms, colors, and fill rules, and hands every outline back as cubic Bézier curves.

```powershell
New-Item -ItemType Directory -Force third_party\nanosvg | Out-Null
$nanosvg = "https://raw.githubusercontent.com/memononen/nanosvg/239e102ec2c691f2902e20ace2ed36ee4a35cfe6"
Invoke-WebRequest "$nanosvg/src/nanosvg.h" -OutFile third_party\nanosvg\nanosvg.h
Invoke-WebRequest "$nanosvg/LICENSE.txt" -OutFile third_party\nanosvg\LICENSE.txt
```

Expected: `nanosvg.h` 88,980 bytes and `LICENSE.txt` 880.

## 2. The even-odd rule

### 2.1 The idea

Lesson 23 counted crossings into a winding number. The **nonzero** rule fills wherever the winding number isn't 0. The **even-odd** rule fills wherever it's odd. They differ only where contours overlap. Two contours going the same direction, one inside the other, give winding 2 in the inner one: nonzero fills it, even-odd leaves a hole. Many SVG editors draw holes that way, and mark the path `fill-rule="evenodd"`.

The reference shader already has both. In `CalcCoverage`, if the shader is compiled with `SLUG_EVENODD` defined, it checks a flag, `0x1000`, in the glyph data, and for flagged glyphs replaces `saturate(coverage)` with

```text
coverage = 1 − |1 − frac(coverage / 2) × 2|
```

That's a triangle wave: 0 at 0, 1 at 1, 0 at 2, 1 at 3, and linear in between, so a pixel on the edge between winding 1 and winding 2 still gets a partial coverage.

The flag travels in `tex.w`. The vertex shader splits `tex.w` into its low 16 bits (the highest vertical band) and its high 16 bits, passed to the pixel shader as `glyph.w`. The pixel shader takes the highest horizontal band from `glyph.w & 0xFF` and the flags from the same value. So the flag `0x1000` goes in bit 12 of the high half: bit 28 of `tex.w`. That's why Lesson 23 limited band counts to 256.

### 2.2 The code

This is a change with no new behavior for existing glyphs, so it comes first, and the 22 tests must stay green.

In `slug/slug.h`, add the flag after `SLUG_BAND_EPSILON`:

```c file:slug/slug.h
// SlugGlyph.flags: fill with the even-odd rule instead of nonzero. The
// vertex shader puts the flags in the top half of tex.w; the pixel shader
// tests this bit when it is compiled with SLUG_EVENODD defined.
#define SLUG_EVEN_ODD 0x1000u
```

and a field at the end of `SlugGlyph`, after `v_bands`:

```c file:slug/slug.h
    uint16_t flags;        // 0 or SLUG_EVEN_ODD
```

In `slug/slug.c`, `slug_add_glyph` starts every glyph with no flags: add `, 0` at the end of the `SlugGlyph g = { ... }` initializer, so it ends `(uint16_t)h_bands, (uint16_t)v_bands, 0 };`. In `slug_glyph_vertices`, put the flags into the high half of the maxima:

```c file:slug/slug.c
    uint32_t maxima = ((uint32_t)glyph->v_bands - 1u) | (((uint32_t)glyph->h_bands - 1u) << 16) |
                      ((uint32_t)glyph->flags << 16);
```

Replace `calc_coverage` with the shader's full version:

```c file:slug/slug.c
static float calc_coverage(float xcov, float ycov, float xwgt, float ywgt, int flags)
{
    float coverage = fmaxf(fabsf((xcov * xwgt) + (ycov * ywgt)) / fmaxf(xwgt + ywgt, 1.0f / 65536.0f),
                           fminf(fabsf(xcov), fabsf(ycov)));
    // As compiled with SLUG_EVENODD defined; SLUG_WEIGHT is left out.
    if ((flags & 0x1000) == 0) {
        // The nonzero fill rule.
        coverage = saturate(coverage);
    } else {
        // The even-odd fill rule: 1 at odd winding numbers, 0 at even ones.
        float half = coverage * 0.5f;
        coverage = 1.0f - fabsf(1.0f - ((half - floorf(half)) * 2.0f));
    }
    return coverage;
}
```

and pass it the flags, at the end of `slug_coverage`:

```c file:slug/slug.c
    return calc_coverage(xcov, ycov, xwgt, ywgt, (int)(gy >> 16));
```

`gy >> 16` is the whole high half, `glyph.w` in the shader, so the band count's bits are in it too; the `& 0x1000` picks out only the flag.

> [!success] Green
> `[  PASSED  ] 22 tests.` Nothing sets the flag yet, so nothing changed. §5's tests are where it gets used.

## 3. From cubic to quadratic

### 3.1 The math

A cubic Bézier has two control points: p0, c1, c2, p3. A quadratic can't follow an S shape, and can only approximate other cubics, so the plan is: split the cubic into pieces small enough that one quadratic per piece is within a tolerance.

For one quadratic replacing a whole cubic, a good control point is

```text
q = (3 (c1 + c2) − (p0 + p3)) / 4
```

The quadratic then has the same ends as the cubic, and the same point at t = ½: both give (p0 + 3 c1 + 3 c2 + p3) / 8 there. How far apart can they get? Write the cubic in powers of t. Its t³ coefficient is the **third difference**, d = p3 − 3 c2 + 3 c1 − p0, which is zero exactly when the cubic is really a quadratic. The difference between the cubic and the quadratic is a cubic polynomial with that same t³ coefficient, and it's zero at t = 0, ½, and 1, so it must be

```text
cubic(t) − quadratic(t) = d · t (t − ½)(t − 1)
```

On [0, 1], |t (t − ½)(t − 1)| is largest at t = ½ ± √3/6, where it's √3/36. So the two curves, compared at the same t, are never more than

```text
error = (√3 / 36) |d|
```

apart.

Now split the cubic at t = 1/n, 2/n, ... into n pieces. Each piece is itself a cubic, and its third difference is the original one divided by n³, because the third difference measures the t³ term, and a piece covers 1/n of t. So n pieces are each within error / n³, and the smallest n that meets a tolerance is

```text
n = ceil(cbrt(error / tolerance))
```

For each piece, `slug_cubic_to_quads` computes the piece's own cubic control points from the cubic's position and slope at the piece's ends: a third of the way along each tangent, scaled to the piece's share of t. Then it applies the formula for q. Neighboring pieces share their endpoint exactly, because each piece starts at the previous piece's end point, the same `SlugPoint`, so the outline has no gaps.

**Straight lines.** nanosvg returns even a straight `L` segment as a cubic, with its control points a third and two thirds of the way along. That cubic is exactly a line, and the formula would make its quadratic control point the line's midpoint. The converter checks for that case first and writes { p0, p3, p3 }, the line encoding Slug's README recommends. The check uses 1% of the tolerance: control points that close to the segment, and between its ends, are on it.

### 3.2 The tests

Put this in `slug/slug_svg.h`:

```c file:slug/slug_svg.h
#ifndef SLUG_SVG_H
#define SLUG_SVG_H

#include "slug.h"

// The layers of every icon: one glyph and one color per filled SVG shape.
typedef struct SlugLayers {
    SlugGlyph *glyphs;
    float (*colors)[4];  // straight (not premultiplied) RGBA
    uint32_t count;
    uint32_t capacity;
} SlugLayers;

// One icon: a run of layers, drawn first to last.
typedef struct SlugIcon {
    uint32_t first_layer;
    uint32_t layer_count;
    float width;   // em units; the longer side of the SVG is 1 em
    float height;
} SlugIcon;

// Splits the cubic curve p0 c1 c2 p3 into quadratic curves that stay within
// tolerance of it. A straight cubic becomes one line { p0, p3, p3 }. Returns
// how many quadratics it wrote, or 0 if more than max_out are needed.
uint32_t slug_cubic_to_quads(SlugPoint p0, SlugPoint c1, SlugPoint c2, SlugPoint p3, float tolerance,
                             SlugQuad *out, uint32_t max_out);

// Parses SVG text (nanosvg modifies it) and adds one layer per visible,
// solid-filled shape. tolerance is in em units.
bool slug_bake_svg(SlugAtlas *atlas, SlugLayers *layers, char *svg, float tolerance, SlugIcon *icon,
                   Error *err);

// Four vertices per layer: the icon with its bottom-left corner at (x, y),
// size object units per em. Returns how many layers it wrote.
uint32_t slug_layout_icon(const SlugLayers *layers, const SlugIcon *icon, float x, float y, float size,
                          SlugVertex *out, uint32_t max_quads);

#endif
```

`SlugLayers` is the icon equivalent of a font's `glyphs` array: a glyph and a color per layer, in arrays the caller owns. A `SlugIcon` is a run of layers. The colors are stored straight, not premultiplied; `slug_glyph_vertices` premultiplies them.

Save this icon as `assets/icons/planet.svg`. I drew it for these tests: a circle, a ring made of two same-direction contours with `fill-rule="evenodd"`, and a star of straight lines.

```xml file:assets/icons/planet.svg
<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64" viewBox="0 0 64 64">
  <circle id="planet" cx="32" cy="32" r="18" fill="#e0703a"/>
  <path id="ring" fill="#ffd36b" fill-rule="evenodd"
        d="M2 40 C2 30 62 18 62 26 C62 36 2 48 2 40 Z M9 38.5 C11 33 55 23 55 27.5 C53 33 11 43 9 38.5 Z"/>
  <path id="star" fill="#ffffff" d="M52 4 L54 10 L60 12 L54 14 L52 20 L50 14 L44 12 L50 10 Z"/>
</svg>
```

Put this in `memory_test/slug_svg_test.c`:

```c file:memory_test/slug_svg_test.c
#define _CRT_SECURE_NO_WARNINGS
#include "utest.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../slug/slug_svg.h"

#define ICON_PATH "assets/icons/planet.svg"

static char svg_text[1 << 16];
static float svg_curves[SLUG_TEXTURE_WIDTH][4];
static uint16_t svg_bands[SLUG_TEXTURE_WIDTH * 2][2];
static SlugGlyph layer_glyphs[16];
static float layer_colors[16][4];

static bool read_icon(void)
{
    FILE *file = fopen(ICON_PATH, "rb");
    if (file == NULL) {
        return false;
    }
    size_t size = fread(svg_text, 1, sizeof(svg_text) - 1, file);
    fclose(file);
    svg_text[size] = '\0';
    return size > 0;
}

static SlugAtlas svg_atlas(void)
{
    SlugAtlas atlas = { .curves = svg_curves, .curve_count = 0, .curve_capacity = SLUG_TEXTURE_WIDTH, .bands = svg_bands, .band_count = 0, .band_capacity = SLUG_TEXTURE_WIDTH * 2 };
    return atlas;
}

static SlugLayers svg_layers(void)
{
    SlugLayers layers = { .glyphs = layer_glyphs, .colors = layer_colors, .count = 0, .capacity = 16 };
    return layers;
}

static SlugPoint cubic_point(SlugPoint p0, SlugPoint c1, SlugPoint c2, SlugPoint p3, float t)
{
    float u = 1.0f - t;
    float a = u * u * u;
    float b = 3.0f * u * u * t;
    float c = 3.0f * u * t * t;
    float d = t * t * t;
    SlugPoint p = { .x = (a * p0.x) + (b * c1.x) + (c * c2.x) + (d * p3.x), .y = (a * p0.y) + (b * c1.y) + (c * c2.y) + (d * p3.y) };
    return p;
}

static SlugPoint quad_point(const SlugQuad *q, float t)
{
    float u = 1.0f - t;
    SlugPoint p = {
        .x = ((u * u) * q->p1.x) + ((2.0f * u * t) * q->p2.x) + ((t * t) * q->p3.x),
        .y = ((u * u) * q->p1.y) + ((2.0f * u * t) * q->p2.y) + ((t * t) * q->p3.y),
    };
    return p;
}

// ---- Cubic to quadratic ----

UTEST(SlugCubic, AStraightCubicIsOneLine)
{
    // nanosvg's lineTo: control points a third and two thirds of the way.
    SlugPoint p0 = { .x = 0.0f, .y = 0.0f };
    SlugPoint p3 = { .x = 0.9f, .y = 0.3f };
    SlugPoint c1 = { .x = 0.3f, .y = 0.1f };
    SlugPoint c2 = { .x = 0.6f, .y = 0.2f };
    SlugQuad out[8];
    ASSERT_EQ(1u, slug_cubic_to_quads(p0, c1, c2, p3, 0.001f, out, 8));
    EXPECT_EQ(0.9f, out[0].p2.x);
    EXPECT_EQ(0.3f, out[0].p2.y);
}

UTEST(SlugCubic, StaysWithinTheTolerance)
{
    // An S curve: no single quadratic can follow it.
    SlugPoint p0 = { .x = 0.0f, .y = 0.0f };
    SlugPoint c1 = { .x = 1.0f, .y = 0.0f };
    SlugPoint c2 = { .x = 0.0f, .y = 1.0f };
    SlugPoint p3 = { .x = 1.0f, .y = 1.0f };
    const float tolerances[3] = { 0.01f, 0.001f, 0.0001f };
    uint32_t previous = 0;
    for (int k = 0; k < 3; ++k) {
        SlugQuad out[64];
        uint32_t n = slug_cubic_to_quads(p0, c1, c2, p3, tolerances[k], out, 64);
        ASSERT_GT(n, previous);
        previous = n;
        // Piece i covers t in [i/n, (i+1)/n] of the cubic.
        float worst = 0.0f;
        for (uint32_t i = 0; i < n; ++i) {
            for (int s = 0; s <= 32; ++s) {
                float t = (float)s / 32.0f;
                SlugPoint a = cubic_point(p0, c1, c2, p3, ((float)i + t) / (float)n);
                SlugPoint b = quad_point(&out[i], t);
                float d = sqrtf(((a.x - b.x) * (a.x - b.x)) + ((a.y - b.y) * (a.y - b.y)));
                worst = (d > worst) ? d : worst;
            }
        }
        printf("  tolerance %g: %u quadratics, worst %g\n", (double)tolerances[k], n, (double)worst);
        EXPECT_LE(worst, tolerances[k]);
    }
}

UTEST(SlugCubic, ThePiecesJoinExactly)
{
    SlugPoint p0 = { .x = 0.0f, .y = 0.0f };
    SlugPoint c1 = { .x = 1.0f, .y = 0.0f };
    SlugPoint c2 = { .x = 0.0f, .y = 1.0f };
    SlugPoint p3 = { .x = 1.0f, .y = 1.0f };
    SlugQuad out[64];
    uint32_t n = slug_cubic_to_quads(p0, c1, c2, p3, 0.001f, out, 64);
    ASSERT_GT(n, 1u);
    EXPECT_EQ(0, memcmp(&out[0].p1, &p0, sizeof(p0)));
    EXPECT_EQ(0, memcmp(&out[n - 1].p3, &p3, sizeof(p3)));
    for (uint32_t i = 0; (i + 1) < n; ++i) {
        EXPECT_EQ(0, memcmp(&out[i].p3, &out[i + 1].p1, sizeof(SlugPoint)));
    }
}

// ---- The icon ----

static float layer_coverage(const SlugAtlas *atlas, const SlugLayers *layers, uint32_t layer, float x,
                            float y, float ppem)
{
    SlugVertex v[4];
    slug_glyph_vertices(&layers->glyphs[layer], 0.0f, 0.0f, ppem, layers->colors[layer], v);
    return slug_coverage(atlas, &v[0], x, y, ppem, ppem);
}

UTEST(SlugSvg, BakesOneLayerPerShape)
{
    ASSERT_TRUE(read_icon());
    SlugAtlas atlas = svg_atlas();
    SlugLayers layers = svg_layers();
    SlugIcon icon;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_bake_svg(&atlas, &layers, svg_text, 1.0f / 1024.0f, &icon, &err), err.message);
    EXPECT_EQ(3u, icon.layer_count);
    EXPECT_EQ(1.0f, icon.width);
    // #e0703a, the planet.
    EXPECT_NEAR(224.0f / 255.0f, layers.colors[0][0], 1e-6f);
    EXPECT_NEAR(112.0f / 255.0f, layers.colors[0][1], 1e-6f);
    EXPECT_NEAR(58.0f / 255.0f, layers.colors[0][2], 1e-6f);
    EXPECT_EQ(0u, (unsigned)layers.glyphs[0].flags);
    EXPECT_EQ(SLUG_EVEN_ODD, (unsigned)layers.glyphs[1].flags);
    printf("  %u curve texels, %u band texels\n", atlas.curve_count, atlas.band_count);
}

UTEST(SlugSvg, TheCircleKeepsItsRadius)
{
    ASSERT_TRUE(read_icon());
    SlugAtlas atlas = svg_atlas();
    SlugLayers layers = svg_layers();
    SlugIcon icon;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_bake_svg(&atlas, &layers, svg_text, 1.0f / 1024.0f, &icon, &err), err.message);
    // The planet: center (32, 32), radius 18, of 64 units per em. Check
    // 0.25 units inside and outside, along several directions.
    for (int k = 0; k < 16; ++k) {
        float a = (6.2831853f * (float)k) / 16.0f;
        float in = 17.75f / 64.0f;
        float out = 18.25f / 64.0f;
        float cx = 0.5f;
        float cy = 0.5f;
        EXPECT_EQ(1.0f, layer_coverage(&atlas, &layers, 0, cx + (in * cosf(a)), cy + (in * sinf(a)), 1024.0f));
        EXPECT_EQ(0.0f, layer_coverage(&atlas, &layers, 0, cx + (out * cosf(a)), cy + (out * sinf(a)), 1024.0f));
    }
}

UTEST(SlugSvg, EvenOddLeavesTheRingsHole)
{
    ASSERT_TRUE(read_icon());
    SlugAtlas atlas = svg_atlas();
    SlugLayers layers = svg_layers();
    SlugIcon icon;
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_bake_svg(&atlas, &layers, svg_text, 1.0f / 1024.0f, &icon, &err), err.message);
    // (32, 31) in SVG units is inside both of the ring's contours: winding 2.
    float x = 32.0f / 64.0f;
    float y = (64.0f - 31.0f) / 64.0f;
    EXPECT_EQ(0.0f, layer_coverage(&atlas, &layers, 1, x, y, 1024.0f));
    // The same point with the nonzero rule is covered.
    layers.glyphs[1].flags = 0;
    EXPECT_EQ(1.0f, layer_coverage(&atlas, &layers, 1, x, y, 1024.0f));
    // (32, 38) is inside the outer contour only: winding 1, covered either way.
    layers.glyphs[1].flags = SLUG_EVEN_ODD;
    EXPECT_EQ(1.0f, layer_coverage(&atlas, &layers, 1, x, (64.0f - 38.0f) / 64.0f, 1024.0f));
}

UTEST(SlugSvg, AFailedIconLeavesEverythingUnchanged)
{
    ASSERT_TRUE(read_icon());
    SlugAtlas atlas = svg_atlas();
    atlas.band_capacity = 40;  // enough for the planet, not for the ring
    SlugLayers layers = svg_layers();
    SlugIcon icon;
    Error err = { 0 };
    EXPECT_FALSE(slug_bake_svg(&atlas, &layers, svg_text, 1.0f / 1024.0f, &icon, &err));
    EXPECT_EQ(0u, atlas.curve_count);
    EXPECT_EQ(0u, atlas.band_count);
    EXPECT_EQ(0u, layers.count);
}
```

What each test checks:

- `AStraightCubicIsOneLine`: nanosvg's form of a line becomes one line, { p0, p3, p3 }.
- `StaysWithinTheTolerance`: an S curve, at three tolerances; the number of pieces must grow, and every point of each piece must be within the tolerance of the matching point of the cubic. That's a stricter check than "close to the curve somewhere": it compares the same parameter values.
- `ThePiecesJoinExactly`: the pieces start at p0, end at p3, and each starts bit-for-bit where the last one ended.
- `BakesOneLayerPerShape`: three layers, the longer side 1 em, the planet's color decoded from `#e0703a`, and the ring, and only the ring, flagged even-odd.
- `TheCircleKeepsItsRadius`: a quarter of a unit inside the planet's edge is covered and a quarter outside isn't, in 16 directions.
- `EvenOddLeavesTheRingsHole`: a point inside both of the ring's contours is empty with even-odd and covered with nonzero; a point inside only the outer one is covered either way.
- `AFailedIconLeavesEverythingUnchanged`: with room for the planet but not the ring, the bake fails and the atlas and the layers are as they were.

Start `slug/slug_svg.c` with stubs:

```c file:slug/slug_svg.c
#include "slug_svg.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

uint32_t slug_cubic_to_quads(SlugPoint p0, SlugPoint c1, SlugPoint c2, SlugPoint p3, float tolerance,
                             SlugQuad *out, uint32_t max_out)
{
    (void)p0;
    (void)c1;
    (void)c2;
    (void)p3;
    (void)tolerance;
    (void)out;
    (void)max_out;
    return 0;
}

bool slug_bake_svg(SlugAtlas *atlas, SlugLayers *layers, char *svg, float tolerance, SlugIcon *icon,
                   Error *err)
{
    (void)atlas;
    (void)layers;
    (void)svg;
    (void)tolerance;
    (void)icon;
    SET_ERROR(err, "slug_bake_svg: not implemented");
    return false;
}

uint32_t slug_layout_icon(const SlugLayers *layers, const SlugIcon *icon, float x, float y, float size,
                          SlugVertex *out, uint32_t max_quads)
{
    (void)layers;
    (void)icon;
    (void)x;
    (void)y;
    (void)size;
    (void)out;
    (void)max_quads;
    return 0;
}
```

In `build.c`:

```c file:build.c
#define SLUG_SOURCES " slug\\slug.c slug\\slug_font.c slug\\slug_svg.c"
```

and add `" memory_test\\slug_svg_test.c"` after `" memory_test\\slug_font_test.c"` in `COMPILE_TESTS`.

> [!failure] Red
> ```
> memory_test\slug_svg_test.c:73: Failure (Expected == Actual)
> [  FAILED  ] SlugCubic.AStraightCubicIsOneLine
> memory_test\slug_svg_test.c:90: Failure (Expected > Actual)
> [  FAILED  ] SlugCubic.StaysWithinTheTolerance
> memory_test\slug_svg_test.c:116: Failure (Expected > Actual)
> [  FAILED  ] SlugCubic.ThePiecesJoinExactly
> memory_test\slug_svg_test.c:141: Failure
>   Expected : true
>     Actual : false
>    Message : slug_bake_svg: not implemented
> [  FAILED  ] SlugSvg.BakesOneLayerPerShape
> ...
> [  PASSED  ] 23 tests.
> ```
> Six fail. `AFailedIconLeavesEverythingUnchanged` passes against the stub, which fails without touching anything.

### 3.3 The code

Replace the `slug_cubic_to_quads` stub with:

```c file:slug/slug_svg.c
static SlugPoint lerp(SlugPoint a, SlugPoint b, float t)
{
    SlugPoint p = { .x = a.x + ((b.x - a.x) * t), .y = a.y + ((b.y - a.y) * t) };
    return p;
}

static float length(float x, float y)
{
    return sqrtf((x * x) + (y * y));
}

// Whether p is between a and b along the line through them.
static bool between(SlugPoint p, SlugPoint a, SlugPoint b)
{
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float along = ((p.x - a.x) * dx) + ((p.y - a.y) * dy);
    return (along >= 0.0f) && (along <= ((dx * dx) + (dy * dy)));
}

// Distance from p to the line through a and b.
static float distance_to_line(SlugPoint p, SlugPoint a, SlugPoint b)
{
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float d = length(dx, dy);
    if (d == 0.0f) {
        return length(p.x - a.x, p.y - a.y);
    }
    return fabsf(((p.x - a.x) * dy) - ((p.y - a.y) * dx)) / d;
}

// The cubic at t, by de Casteljau.
static SlugPoint cubic_at(SlugPoint p0, SlugPoint c1, SlugPoint c2, SlugPoint p3, float t)
{
    SlugPoint a = lerp(p0, c1, t);
    SlugPoint b = lerp(c1, c2, t);
    SlugPoint c = lerp(c2, p3, t);
    return lerp(lerp(a, b, t), lerp(b, c, t), t);
}

// The cubic's derivative at t.
static SlugPoint cubic_slope(SlugPoint p0, SlugPoint c1, SlugPoint c2, SlugPoint p3, float t)
{
    float u = 1.0f - t;
    float a = 3.0f * u * u;
    float b = 6.0f * u * t;
    float c = 3.0f * t * t;
    SlugPoint d = {
        .x = (a * (c1.x - p0.x)) + (b * (c2.x - c1.x)) + (c * (p3.x - c2.x)),
        .y = (a * (c1.y - p0.y)) + (b * (c2.y - c1.y)) + (c * (p3.y - c2.y)),
    };
    return d;
}

uint32_t slug_cubic_to_quads(SlugPoint p0, SlugPoint c1, SlugPoint c2, SlugPoint p3, float tolerance,
                             SlugQuad *out, uint32_t max_out)
{
    if (max_out == 0) {
        return 0;
    }
    // Both control points on the segment from p0 to p3: a straight line.
    if ((distance_to_line(c1, p0, p3) <= (tolerance * 0.01f)) && between(c1, p0, p3) &&
        (distance_to_line(c2, p0, p3) <= (tolerance * 0.01f)) && between(c2, p0, p3)) {
        out[0] = (SlugQuad){ .p1 = p0, .p2 = p3, .p3 = p3 };
        return 1;
    }

    // One quadratic with control point (3 (c1 + c2) - (p0 + p3)) / 4 is off
    // by at most sqrt(3) / 36 |p3 - 3 c2 + 3 c1 - p0|. Splitting the cubic
    // into n equal pieces divides that third difference by n^3.
    float dx = ((p3.x - (3.0f * c2.x)) + (3.0f * c1.x)) - p0.x;
    float dy = ((p3.y - (3.0f * c2.y)) + (3.0f * c1.y)) - p0.y;
    float error = (sqrtf(3.0f) / 36.0f) * length(dx, dy);
    uint32_t n = (uint32_t)ceilf(cbrtf(error / tolerance));
    n = (n < 1u) ? 1u : n;
    if (n > max_out) {
        return 0;
    }

    SlugPoint start = p0;
    for (uint32_t i = 0; i < n; ++i) {
        float t0 = (float)i / (float)n;
        float t1 = (float)(i + 1) / (float)n;
        // The piece's own cubic: the ends, and control points a third of
        // the way along the tangents.
        SlugPoint end = (i == (n - 1)) ? p3 : cubic_at(p0, c1, c2, p3, t1);
        SlugPoint s0 = cubic_slope(p0, c1, c2, p3, t0);
        SlugPoint s1 = cubic_slope(p0, c1, c2, p3, t1);
        float third = (t1 - t0) / 3.0f;
        SlugPoint q1 = { .x = start.x + (s0.x * third), .y = start.y + (s0.y * third) };
        SlugPoint q2 = { .x = end.x - (s1.x * third), .y = end.y - (s1.y * third) };
        SlugPoint control = {
            .x = ((3.0f * (q1.x + q2.x)) - (start.x + end.x)) / 4.0f,
            .y = ((3.0f * (q1.y + q2.y)) - (start.y + end.y)) / 4.0f,
        };
        out[i] = (SlugQuad){ .p1 = start, .p2 = control, .p3 = end };
        start = end;
    }
    return n;
}
```

> [!success] Green
> ```
>   tolerance 0.01: 3 quadratics, worst 0.00796128
>   tolerance 0.001: 6 quadratics, worst 0.000995229
>   tolerance 0.0001: 13 quadratics, worst 9.79009e-05
> [  PASSED  ] 26 tests.
> ```
> Each tenfold tighter tolerance roughly doubles the pieces: the cube root of 10 is 2.15. The three SVG tests still fail on the stub.

## 4. Baking an SVG

### 4.1 What nanosvg gives you

`nsvgParse` returns an `NSVGimage` with a width, a height, and a linked list of `NSVGshape`s in painting order. Each shape has a fill (`NSVG_PAINT_NONE`, `NSVG_PAINT_COLOR`, or a gradient), a fill rule, an opacity, an `id`, and a linked list of `NSVGpath`s, one per contour. A path's `pts` array is a start point followed by three points per cubic: c1, c2, end. Everything is already transformed into the SVG's own units, with y going **down**. nanosvg also modifies the text you give it while parsing, which is why `slug_bake_svg` takes a `char *`, not a `const char *`.

`slug_bake_svg`:

- **Scales** so the longer side of the SVG is 1 em, and **flips** y: em y = (height − svg y) / longer side. A 64 × 64 icon is the em square, like a glyph.
- **Converts** each path's cubics with `slug_cubic_to_quads`, skipping zero-length ones (nanosvg closes an already-closed path with one), and **closes** every contour with a line if it doesn't end at its start. An SVG fill is always closed, even when the path has no `Z`.
- Makes one **layer** per visible, filled shape: the shape's curves go through `slug_choose_bands` and `slug_add_glyph`, its fill rule becomes the flag, and its color becomes the layer's color. nanosvg packs a color as `0xAABBGGRR`: red in the lowest byte. The shape's opacity multiplies the alpha.
- **Refuses** a gradient fill with a message naming the shape, and a shape with more than 1,024 curves. **Ignores** strokes: only fills are drawn. To draw a stroked outline, turn the stroke into a filled shape in your editor (in Inkscape, Path ▸ Stroke to Path).
- On any failure, puts the atlas and the layer count back, as `slug_bake_font` does.

`slug_layout_icon` writes a quad per layer, each with its own color, all at the same position and size. The index buffer draws them in order, so later layers blend over earlier ones: the painter's algorithm, as in SVG.

### 4.2 The code

At the top of `slug/slug_svg.c`, after the includes, add nanosvg's implementation, with its warnings silenced for that one include:

```c file:slug/slug_svg.c
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4244 4456 4701 4702 4996)
#endif
#define NANOSVG_IMPLEMENTATION
#include "../third_party/nanosvg/nanosvg.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
```

clang on Windows also defines `_MSC_VER`, so the clang check comes first; otherwise clang would get MSVC's `#pragma warning`, which it ignores, and print nanosvg's `-Wsign-compare` warnings.

Replace the `slug_bake_svg` and `slug_layout_icon` stubs with:

```c file:slug/slug_svg.c
static bool same_point(SlugPoint a, SlugPoint b)
{
    return (a.x == b.x) && (a.y == b.y);
}

bool slug_bake_svg(SlugAtlas *atlas, SlugLayers *layers, char *svg, float tolerance, SlugIcon *icon,
                   Error *err)
{
    NSVGimage *image = nsvgParse(svg, "px", 96.0f);
    if ((image == NULL) || (image->width <= 0.0f) || (image->height <= 0.0f)) {
        SET_ERROR(err, "slug_bake_svg: not an SVG with a size");
        nsvgDelete(image);
        return false;
    }
    // SVG y goes down; em y goes up. The longer side becomes 1 em.
    float units = (image->width > image->height) ? image->width : image->height;
    float em = 1.0f / units;

    SlugAtlas atlas_before = *atlas;
    uint32_t layers_before = layers->count;
    static SlugQuad quads[SLUG_MAX_GLYPH_CURVES];
    bool ok = true;

    for (NSVGshape *shape = image->shapes; (shape != NULL) && ok; shape = shape->next) {
        if (((shape->flags & NSVG_FLAGS_VISIBLE) == 0) || (shape->fill.type == NSVG_PAINT_NONE)) {
            continue;
        }
        if (shape->fill.type != NSVG_PAINT_COLOR) {
            SET_ERROR(err, "slug_bake_svg: shape '%s' has a gradient fill; only solid colors are supported", shape->id);
            ok = false;
            break;
        }
        uint32_t count = 0;
        for (NSVGpath *path = shape->paths; (path != NULL) && ok; path = path->next) {
            // pts: x0 y0, then three points per cubic.
            SlugPoint first = { .x = path->pts[0] * em, .y = (image->height - path->pts[1]) * em };
            SlugPoint start = first;
            for (int i = 1; (i + 2) < path->npts; i += 3) {
                const float *p = &path->pts[i * 2];
                SlugPoint c1 = { .x = p[0] * em, .y = (image->height - p[1]) * em };
                SlugPoint c2 = { .x = p[2] * em, .y = (image->height - p[3]) * em };
                SlugPoint end = { .x = p[4] * em, .y = (image->height - p[5]) * em };
                if (same_point(start, c1) && same_point(c1, c2) && same_point(c2, end)) {
                    continue;  // zero length: nanosvg closes a path that already ends at its start
                }
                uint32_t n = slug_cubic_to_quads(start, c1, c2, end, tolerance, &quads[count],
                                                 SLUG_MAX_GLYPH_CURVES - count);
                if (n == 0) {
                    SET_ERROR(err, "slug_bake_svg: shape '%s' needs more than %u curves", shape->id,
                              SLUG_MAX_GLYPH_CURVES);
                    ok = false;
                    break;
                }
                count += n;
                start = end;
            }
            // A fill is always closed, whether or not the path says so.
            if (ok && !same_point(start, first)) {
                if (count == SLUG_MAX_GLYPH_CURVES) {
                    SET_ERROR(err, "slug_bake_svg: shape '%s' needs more than %u curves", shape->id,
                              SLUG_MAX_GLYPH_CURVES);
                    ok = false;
                    break;
                }
                quads[count] = (SlugQuad){ .p1 = start, .p2 = first, .p3 = first };
                count += 1;
            }
        }
        if (!ok || (count == 0)) {
            continue;
        }
        if (layers->count == layers->capacity) {
            SET_ERROR(err, "slug_bake_svg: more than %u layers", layers->capacity);
            ok = false;
            break;
        }
        SlugGlyph *glyph = &layers->glyphs[layers->count];
        uint32_t h = slug_choose_bands(quads, count, true);
        uint32_t v = slug_choose_bands(quads, count, false);
        if (!slug_add_glyph(atlas, quads, count, h, v, glyph, err)) {
            ok = false;
            break;
        }
        glyph->flags = (shape->fillRule == NSVG_FILLRULE_EVENODD) ? (uint16_t)SLUG_EVEN_ODD : 0;
        // nanosvg packs colors as 0xAABBGGRR.
        uint32_t rgba = shape->fill.color;
        float *color = layers->colors[layers->count];
        color[0] = (float)(rgba & 0xFFu) / 255.0f;
        color[1] = (float)((rgba >> 8) & 0xFFu) / 255.0f;
        color[2] = (float)((rgba >> 16) & 0xFFu) / 255.0f;
        color[3] = ((float)((rgba >> 24) & 0xFFu) / 255.0f) * shape->opacity;
        layers->count += 1;
    }

    if (ok) {
        icon->first_layer = layers_before;
        icon->layer_count = layers->count - layers_before;
        icon->width = image->width * em;
        icon->height = image->height * em;
    } else {
        *atlas = atlas_before;
        layers->count = layers_before;
    }
    nsvgDelete(image);
    return ok;
}

uint32_t slug_layout_icon(const SlugLayers *layers, const SlugIcon *icon, float x, float y, float size,
                          SlugVertex *out, uint32_t max_quads)
{
    uint32_t written = 0;
    for (uint32_t i = 0; (i < icon->layer_count) && (written < max_quads); ++i) {
        uint32_t layer = icon->first_layer + i;
        slug_glyph_vertices(&layers->glyphs[layer], x, y, size, layers->colors[layer], &out[written * 4]);
        written += 1;
    }
    return written;
}
```

> [!success] Green
> ```
>   39 curve texels, 198 band texels
> [  PASSED  ] 29 tests.
> ```
> The whole icon, at every size, is 39 curve texels and 198 band texels.

### 4.3 What the even-odd test guards

I broke the even-odd path two ways and ran all 29 tests. With the shader's branch never taken (`if (true)` instead of the flag test), and separately with the flag left out of `tex.w`, the same single test failed:

```text
memory_test\slug_svg_test.c:185: Failure (Expected == Actual)
[  FAILED  ] SlugSvg.EvenOddLeavesTheRingsHole
[  PASSED  ] 28 tests.
```

## 5. The icon on screen

Four changes to `slug/slug_demo.c`:

1. Include `"slug_svg.h"` after `"slug_font.h"`, and add the layer arrays after `static SlugFont font;`:

```c file:slug/slug_demo.c
static SlugGlyph layer_glyphs[64];
static float layer_colors[64][4];
```

2. In `make_slug_shader`, compile the pixel shader with `SLUG_EVENODD` defined. The reference shader turns the branch on with an `#if`, and the simplest way to define it without editing the vendored file is to put the `#define` in front of its text. Replace the line that reads the pixel shader with:

```c file:slug/slug_demo.c
    // SLUG_EVENODD turns on the shader's even-odd branch, chosen per glyph by
    // the E flag in tex.w.
    char *pixel_file = read_text_file("third_party/slug/SlugPixelShader.hlsl");
    char *pixel_source = NULL;
    if (pixel_file != NULL) {
        const char *define = "#define SLUG_EVENODD\n";
        pixel_source = malloc(strlen(define) + strlen(pixel_file) + 1);
        if (pixel_source != NULL) {
            strcpy(pixel_source, define);
            strcat(pixel_source, pixel_file);
        }
        free(pixel_file);
    }
```

Nothing else changes: the rest of the function already frees `pixel_source` and checks for `NULL`.

3. In `init`, after the font is baked, bake the icon, and print both:

```c file:slug/slug_demo.c
    SlugLayers layers = { .glyphs = layer_glyphs, .colors = layer_colors, .count = 0, .capacity = 64 };
    SlugIcon planet;
    char *svg = read_text_file("assets/icons/planet.svg");
    if (svg == NULL) {
        sapp_quit();
        return;
    }
    bool baked = slug_bake_svg(&atlas, &layers, svg, 1.0f / 1024.0f, &planet, &err);
    free(svg);
    if (!baked) {
        printf("slug_demo: %s\n", err.message);
        sapp_quit();
        return;
    }
    printf("slug_demo: %u glyphs and %u layers in %u curve texels and %u band texels\n", font.glyph_count,
           layers.count, atlas.curve_count, atlas.band_count);
```

This replaces the `printf` that reported only the glyphs. The icon goes into the same atlas as the font: one pair of textures for everything Slug draws.

4. After the last `slug_layout_text`, lay out the icon at four sizes:

```c file:slug/slug_demo.c
    quads += slug_layout_icon(&layers, &planet, 40.0f, 20.0f, 220.0f, &vertices[quads * 4], MAX_QUADS - quads);
    quads += slug_layout_icon(&layers, &planet, 280.0f, 20.0f, 64.0f, &vertices[quads * 4], MAX_QUADS - quads);
    quads += slug_layout_icon(&layers, &planet, 360.0f, 20.0f, 24.0f, &vertices[quads * 4], MAX_QUADS - quads);
    quads += slug_layout_icon(&layers, &planet, 400.0f, 20.0f, 12.0f, &vertices[quads * 4], MAX_QUADS - quads);
```

> [!success] Green
> Save. Run `out\slug_demo.exe`: `slug_demo: 94 glyphs and 3 layers in 2457 curve texels and 10773 band texels`. Below the text, the planet at 220 pixels: an orange disc, a pale yellow ring around it with an empty band in its middle where the background and the planet show through, and a white four-pointed star at the top right. The same icon at 64, 24, and 12 pixels to the right of it. The ring passes in front of the whole planet, because it's one shape painted after the disc; to make it pass behind, you'd split it into two shapes in the SVG, with the disc between them. Zoom in on the 12-pixel planet and the even-odd hole is still there.

## 6. When it doesn't work

- **`slug_demo: can't open assets/icons/planet.svg; run from the repository root`**: the icon is missing, or the working directory is wrong.
- **The ring has no hole**: `SLUG_EVENODD` isn't defined when the pixel shader compiles. The flag is set, but without the `#define` the shader's branch doesn't exist and every glyph uses nonzero. The tests can't catch this one, because they run the C port, which always has the branch. Check §5 step 2.
- **`slug_bake_svg: shape 'x' has a gradient fill; only solid colors are supported`**: replace the gradient with a solid color, or split it into a few solid shapes.
- **Shapes missing**: strokes and invisible shapes are skipped. Convert strokes to paths.
- **`slug_bake_svg: not an SVG with a size`**: nanosvg couldn't parse it, or the `svg` element has no `width`, `height`, or `viewBox`.
- **An icon is upside down or tiny**: check the y flip and that `size` is in pixels per em, where the icon's longer side is 1 em.

## Predict, then check

1. Remove `fill-rule="evenodd"` from the ring. What happens to the hole? Which test fails, and with which line?
2. Change the tolerance from 1/1024 to 1/64 em. How many curve texels does the icon use now? At what pixel size would you expect to see the difference in the planet's outline?
3. nanosvg draws a circle as 4 cubics, one per quarter (see `nsvg__parseCircle`). Using §3.1's formula, how many quadratics does each become at 1/1024 em? Check against `atlas.curve_count`.
4. The shader also has a `SLUG_WEIGHT` option that takes the square root of the coverage, making thin strokes look bolder at small sizes. Prepend it too and compare the 9-pixel line of text. Is it better or worse for this font?

## What you proved

**Tested in this lesson:** the cubic converter stays within its tolerance at every compared point and joins its pieces exactly; an SVG with three shapes bakes into three colored layers; the planet keeps its radius to a quarter of an SVG unit; the even-odd flag reaches `calc_coverage` and leaves the ring's hole; and a failed bake leaves the atlas and the layers unchanged.

**What I verified, and what I didn't:** I ran every stage (the flag refactor, the red stubs, the converter, the baker) with MSVC `/std:c11 /W4` and clang `-std=c99 -Wall -Wextra`, with no warnings, and the two mutations in §4.3. I downloaded nanosvg from the URL in §1 and compared it with the tested copy. I built and ran the demo and took the screenshot described in §5. The predictions were not run. SVG features beyond this icon (transforms, arcs, `rect` with rounded corners, `use`) are parsed by nanosvg but not covered by these tests; try your own icons and add a test for each feature you rely on.

## The track so far

Five lessons ago you had no window. Now you have:

- the reference Slug shaders, unmodified, drawing from data you build;
- a C port of both shaders that you can call from a test, checked against two independent methods;
- a builder that turns any set of quadratic curves into Slug's textures;
- a font baker and a text layout, checked against stb_truetype's rasterizer;
- an SVG baker with colored layers and both fill rules.

All of it is plain data in caller-owned arrays: curves, bands, glyph rows, layer rows, and vertices. When the engine starts drawing its RTS interface, these are the tables it will hold, and the host will own the GPU objects.

## Sources and further reading

- Mikko Mononen, [nanosvg](https://github.com/memononen/nanosvg): the comment at the top of `nanosvg.h` describes `NSVGimage`, shapes, paths, and the point layout.
- W3C, [SVG 2, "Painting"](https://www.w3.org/TR/SVG2/painting.html): the `fill-rule` property, with pictures of nonzero and even-odd.
- Eric Lengyel, [Slug reference shaders](https://github.com/EricLengyel/Slug): `CalcCoverage`, with `SLUG_EVENODD` and `SLUG_WEIGHT`.
