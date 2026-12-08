# 24 · Text with Slug

> [!info] What you'll accomplish
> 📦 **Vendor** stb_truetype and one open-licensed font, Audiowide, pinned to exact commits.
>
> 🔤 **Bake** all 95 printable ASCII characters into the atlas, with band counts chosen per glyph.
>
> 📏 **Lay out** text with advances, kerning, and line breaks, and check it against stb_truetype's own rasterizer.
>
> 🔍 **Zoom** with the mouse wheel and watch 9-pixel text stay sharp at 9× its size, from the same data.

**Prerequisites.** Lesson [23](23-how-slug-works-tutorial.md): `slug.c` with its 16 tests passing (Slug's own; Lesson 23 §2 explains the count).

## Where this fits

A font is a set of glyph outlines plus the numbers that place them: how far the pen moves after each character, and how much closer some pairs sit. TrueType outlines are made of **quadratic** curves, the same curves Slug draws, so a glyph goes into the atlas without any conversion. This lesson reads them with stb_truetype, picks bands for each glyph, and lays out lines of text.

| File | What changes | Compiled into |
| --- | --- | --- |
| `third_party/stb/stb_truetype.h`, `third_party/fonts/Audiowide-Regular.ttf`, `OFL.txt` | downloaded | |
| `slug/slug.h`, `slug/slug.c` | `slug_choose_bands` | tests, demo |
| `slug/slug_font.h`, `slug/slug_font.c` | new: bake a font, lay out text | tests, demo |
| `memory_test/slug_test.c` | one test for the band chooser | tests |
| `memory_test/slug_font_test.c` | new: 5 tests | tests |
| `slug/slug_demo.c` | rewritten: text, and zoom | demo |
| `build.c` | the new files | |

## 1. Vendor stb_truetype and a font

stb_truetype is Sean Barrett's single-file TrueType reader, public domain or MIT, your choice. Audiowide is a font by Brian J. Bonislawsky (Astigmatic), under the SIL Open Font License: you may bundle it with a game, and the license must travel with it.

```powershell
New-Item -ItemType Directory -Force third_party\stb, third_party\fonts | Out-Null
Invoke-WebRequest "https://raw.githubusercontent.com/nothings/stb/9f755b604db3492df2cbeb39bf84b81e3e3932e3/stb_truetype.h" -OutFile third_party\stb\stb_truetype.h
$fonts = "https://raw.githubusercontent.com/google/fonts/531939b3ed365d0ee9d985c842062d25830c0ceb/ofl/audiowide"
Invoke-WebRequest "$fonts/Audiowide-Regular.ttf" -OutFile third_party\fonts\Audiowide-Regular.ttf
Invoke-WebRequest "$fonts/OFL.txt" -OutFile third_party\fonts\OFL.txt
Get-FileHash third_party\fonts\Audiowide-Regular.ttf
```

Expected: `stb_truetype.h` 209,182 bytes, `OFL.txt` 4,430, and the font 69,916 bytes with SHA-256 `C7C0F2B0F6FAD8C623E31772CE79F94A4EDB9321FFCE9FCE978EA892D20AE730`. Every number in this lesson's tests comes from this exact file.

Why this font: its outlines are in the `glyf` table, which is quadratic. Fonts whose outlines are in a `CFF` table (most `.otf` files) use **cubic** curves; `slug_bake_font` refuses them with a message, and Lesson 25's cubic-to-quadratic converter is how you'd accept them.

## 2. How many bands?

### 2.1 The idea

Each pixel loops over the curves in its horizontal band and its vertical band. So a glyph's cost is roughly the size of its biggest band. More bands make each band smaller, until they stop helping: a long vertical stroke crosses every horizontal band no matter how thin the bands are. Slug's README says to choose the count that **minimizes the most curves in any single band**. `slug_choose_bands` tries 1 to 16 bands and keeps the best; on a tie it keeps the smaller count, because each band costs a header texel and its own list.

The two directions are chosen separately. Audiowide's 'O' gets 10 horizontal bands and 13 vertical ones.

### 2.2 The test

Add the declaration to `slug/slug.h`, after `slug_add_glyph`:

```c file:slug/slug.h
// The band count, 1 to 16, that minimizes the most curves any one band holds;
// the smallest such count wins a tie. horizontal picks the horizontal bands
// (ranges of y) instead of the vertical ones.
uint32_t slug_choose_bands(const SlugQuad *quads, uint32_t quad_count, bool horizontal);
```

Append this test to the end of `memory_test/slug_test.c`:

```c file:memory_test/slug_test.c
UTEST(SlugBuild, ChoosesTheFewestBandsThatHelp)
{
    SlugQuad quads[16];
    // The square's two vertical edges cross every horizontal band, and its
    // two horizontal edges every vertical band: more bands never help.
    square(quads);
    EXPECT_EQ(1u, slug_choose_bands(quads, 4, true));
    EXPECT_EQ(1u, slug_choose_bands(quads, 4, false));
    // The ring's 16 arcs spread out: 3 bands each way is the best split.
    ring(quads);
    EXPECT_EQ(3u, slug_choose_bands(quads, 16, true));
    EXPECT_EQ(3u, slug_choose_bands(quads, 16, false));
}
```

The square is the case where more bands can't help: its two vertical edges are in every horizontal band. The ring is where they do: the best split is 3 bands each way.

Add a stub to `slug/slug.c`, just before `slug_add_glyph`:

```c file:slug/slug.c
uint32_t slug_choose_bands(const SlugQuad *quads, uint32_t quad_count, bool horizontal)
{
    (void)quads;
    (void)quad_count;
    (void)horizontal;
    return 1;
}
```

> [!failure] Red
> ```
> memory_test\slug_test.c:490: Failure (Expected == Actual)
> memory_test\slug_test.c:491: Failure (Expected == Actual)
> [  FAILED  ] SlugBuild.ChoosesTheFewestBandsThatHelp
> [  PASSED  ] 16 tests.
> ```
> The two square checks pass against the stub, because 1 is their right answer; the ring's two fail.

### 2.3 The code

Replace the stub with:

```c file:slug/slug.c
uint32_t slug_choose_bands(const SlugQuad *quads, uint32_t quad_count, bool horizontal)
{
    if ((quad_count == 0) || (quad_count > SLUG_MAX_GLYPH_CURVES)) {
        return 1;
    }
    int axis = horizontal ? 1 : 0;
    float lo = horizontal ? quads[0].p1.y : quads[0].p1.x;
    float hi = lo;
    for (uint32_t i = 0; i < quad_count; ++i) {
        const SlugQuad *q = &quads[i];
        float a1 = horizontal ? q->p1.y : q->p1.x;
        float a2 = horizontal ? q->p2.y : q->p2.x;
        float a3 = horizontal ? q->p3.y : q->p3.x;
        lo = fminf(lo, min3(a1, a2, a3));
        hi = fmaxf(hi, max3(a1, a2, a3));
    }
    uint32_t members[SLUG_MAX_GLYPH_CURVES];
    uint32_t best_count = 1;
    uint32_t best_max = 0xFFFFFFFFu;
    for (uint32_t n = 1; n <= 16; ++n) {
        float size = (hi - lo) / (float)n;
        uint32_t most = 0;
        for (uint32_t b = 0; b < n; ++b) {
            float band_lo = (lo + (size * (float)b)) - SLUG_BAND_EPSILON;
            float band_hi = (lo + (size * (float)(b + 1))) + SLUG_BAND_EPSILON;
            uint32_t count = band_members(quads, quad_count, axis, band_lo, band_hi, members);
            most = (count > most) ? count : most;
        }
        if (most < best_max) {
            best_max = most;
            best_count = n;
        }
    }
    return best_count;
}
```

It measures the bands exactly the way `slug_add_glyph` will build them: the same bounds, the same epsilon, and `band_members`, so parallel lines are left out here too.

> [!success] Green
> `[  PASSED  ] 17 tests.`

## 3. Baking a font

### 3.1 What's in a TrueType glyph

stb_truetype hands you a glyph as a list of **vertices**: `STBTT_vmove` starts a contour, `STBTT_vline` draws a line to a point, and `STBTT_vcurve` draws a quadratic curve to a point with a control point `(cx, cy)`. (TrueType stores curves more compactly, with implied on-curve points between two off-curve points; stb_truetype expands those for you.) Coordinates are integers in **font units**, with y up and the origin on the baseline at the pen position. Audiowide has 2,048 font units per em, so multiplying by 1/2048 gives em units, Slug's coordinates. `stbtt_ScaleForMappingEmToPixels(&info, 1.0f)` is exactly that factor.

Each glyph also has an **advance**, how far the pen moves after it, and the font has a **kerning** table: for some pairs, an extra adjustment. Audiowide moves 'X' 40 font units closer after 'D'. And the font has three vertical numbers: the **ascent** above the baseline, the **descent** below it (negative), and the **line gap** between lines.

### 3.2 The tests

Put this in `slug/slug_font.h`:

```c file:slug/slug_font.h
#ifndef SLUG_FONT_H
#define SLUG_FONT_H

#include "slug.h"

// Printable ASCII: ' ' (32) to '~' (126).
#define SLUG_FIRST_CHAR 32
#define SLUG_CHAR_COUNT 95
#define SLUG_NO_OUTLINE 0xFFFFu

typedef struct SlugFont {
    float ascent;     // em units above the baseline
    float descent;    // em units below the baseline (negative)
    float line_gap;   // em units between one line's descent and the next one's ascent
    float advance[SLUG_CHAR_COUNT];                 // pen movement after each character
    float kern[SLUG_CHAR_COUNT][SLUG_CHAR_COUNT];   // extra movement between a pair
    uint16_t outline[SLUG_CHAR_COUNT];              // row in glyphs, or SLUG_NO_OUTLINE
    SlugGlyph glyphs[SLUG_CHAR_COUNT];
    uint32_t glyph_count;
} SlugFont;

// Bakes printable ASCII from a TrueType file in memory into the atlas.
bool slug_bake_font(SlugAtlas *atlas, const unsigned char *ttf, SlugFont *font, Error *err);

// Lays out text with its first baseline at (x, y), size object units per em.
// Writes four vertices per visible character; returns how many characters
// it wrote. '\n' starts a new line below.
uint32_t slug_layout_text(const SlugFont *font, const char *text, float x, float y, float size,
                          const float color[4], SlugVertex *out, uint32_t max_quads);

#endif
```

A `SlugFont` is plain arrays, indexed by character minus 32. `outline[c]` says which row of `glyphs` holds the character, or `SLUG_NO_OUTLINE` for a space. The kerning is a full 95 × 95 table: 36 KB, and one lookup per character pair.

Put this in `memory_test/slug_font_test.c`:

```c file:memory_test/slug_font_test.c
#define _CRT_SECURE_NO_WARNINGS
#include "utest.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../slug/slug_font.h"
#include "../third_party/stb/stb_truetype.h"

#define FONT_PATH "third_party/fonts/Audiowide-Regular.ttf"

static unsigned char font_file[1 << 20];
static float font_curves[SLUG_TEXTURE_WIDTH * 4][4];
static uint16_t font_bands[SLUG_TEXTURE_WIDTH * 8][2];
static SlugFont font;

static size_t read_font(void)
{
    FILE *file = fopen(FONT_PATH, "rb");
    if (file == NULL) {
        return 0;
    }
    size_t size = fread(font_file, 1, sizeof(font_file), file);
    fclose(file);
    return size;
}

static SlugAtlas font_atlas(void)
{
    SlugAtlas atlas = { .curves = font_curves, .curve_count = 0, .curve_capacity = SLUG_TEXTURE_WIDTH * 4, .bands = font_bands, .band_count = 0, .band_capacity = SLUG_TEXTURE_WIDTH * 8 };
    return atlas;
}

static const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

static float glyph_coverage(const SlugAtlas *atlas, char c, float x, float y, float ppem)
{
    SlugVertex v[4];
    slug_glyph_vertices(&font.glyphs[font.outline[c - SLUG_FIRST_CHAR]], 0.0f, 0.0f, ppem, white, v);
    return slug_coverage(atlas, &v[0], x, y, ppem, ppem);
}

UTEST(SlugFont, BakesEveryPrintableCharacter)
{
    ASSERT_NE((size_t)0, read_font());
    SlugAtlas atlas = font_atlas();
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_bake_font(&atlas, font_file, &font, &err), err.message);
    EXPECT_EQ(94u, font.glyph_count);
    EXPECT_EQ(SLUG_NO_OUTLINE, (unsigned)font.outline[' ' - SLUG_FIRST_CHAR]);
    printf("  %u curve texels, %u band texels, ascent %f descent %f gap %f\n", atlas.curve_count, atlas.band_count,
           (double)font.ascent, (double)font.descent, (double)font.line_gap);
    const SlugGlyph *o = &font.glyphs[font.outline['O' - SLUG_FIRST_CHAR]];
    printf("  O: bounds (%f %f)-(%f %f) bands %u x %u\n", (double)o->x0, (double)o->y0, (double)o->x1, (double)o->y1, o->h_bands, o->v_bands);
}

UTEST(SlugFont, TheOHasAHole)
{
    ASSERT_NE((size_t)0, read_font());
    SlugAtlas atlas = font_atlas();
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_bake_font(&atlas, font_file, &font, &err), err.message);
    const SlugGlyph *o = &font.glyphs[font.outline['O' - SLUG_FIRST_CHAR]];
    float mid_x = (o->x0 + o->x1) * 0.5f;
    float mid_y = (o->y0 + o->y1) * 0.5f;
    EXPECT_EQ(0.0f, glyph_coverage(&atlas, 'O', mid_x, mid_y, 1000.0f));
    EXPECT_EQ(1.0f, glyph_coverage(&atlas, 'O', o->x0 + 0.02f, mid_y, 1000.0f));
}

UTEST(SlugFont, AgreesWithStbTruetypesRasterizer)
{
    ASSERT_NE((size_t)0, read_font());
    SlugAtlas atlas = font_atlas();
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_bake_font(&atlas, font_file, &font, &err), err.message);
    stbtt_fontinfo info;
    ASSERT_TRUE(stbtt_InitFont(&info, font_file, 0) != 0);

    const float ppem = 32.0f;
    float scale = stbtt_ScaleForMappingEmToPixels(&info, ppem);
    float worst = 0.0f;
    double total = 0.0;
    int pixels = 0;
    char worst_char = ' ';
    for (char c = '!'; c <= '~'; ++c) {
        int w;
        int h;
        int xoff;
        int yoff;
        unsigned char *bitmap = stbtt_GetCodepointBitmap(&info, scale, scale, c, &w, &h, &xoff, &yoff);
        for (int j = 0; j < h; ++j) {
            for (int i = 0; i < w; ++i) {
                // stb_truetype's rows go down from the top; em space goes up.
                float x = ((float)(xoff + i) + 0.5f) / ppem;
                float y = -((float)(yoff + j) + 0.5f) / ppem;
                float expected = (float)bitmap[(j * w) + i] / 255.0f;
                float error = fabsf(expected - glyph_coverage(&atlas, c, x, y, ppem));
                if (error > worst) {
                    worst = error;
                    worst_char = c;
                }
                total += error;
                pixels += 1;
            }
        }
        stbtt_FreeBitmap(bitmap, NULL);
    }
    double mean = total / (double)pixels;
    printf("  %d pixels at %.0f px: mean error %.4f, worst %.3f in '%c'\n", pixels, (double)ppem, mean, (double)worst, worst_char);
    EXPECT_LT(mean, 0.02);
}

UTEST(SlugFont, KerningMovesThePen)
{
    ASSERT_NE((size_t)0, read_font());
    SlugAtlas atlas = font_atlas();
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_bake_font(&atlas, font_file, &font, &err), err.message);
    int d = 'D' - SLUG_FIRST_CHAR;
    int x = 'X' - SLUG_FIRST_CHAR;
    // Audiowide moves X 40 font units (of 2048 per em) closer after D.
    EXPECT_NEAR(-40.0f / 2048.0f, font.kern[d][x], 1e-6f);

    SlugVertex v[8];
    ASSERT_EQ(2u, slug_layout_text(&font, "DX", 0.0f, 0.0f, 100.0f, white, v, 2));
    const SlugGlyph *g = &font.glyphs[font.outline[x]];
    float pen = (font.advance[d] + font.kern[d][x]) * 100.0f;
    EXPECT_NEAR(pen + (g->x0 * 100.0f), v[4].pos[0], 1e-3f);
}

UTEST(SlugFont, ANewLineMovesDownOneLine)
{
    ASSERT_NE((size_t)0, read_font());
    SlugAtlas atlas = font_atlas();
    Error err = { 0 };
    ASSERT_TRUE_MSG(slug_bake_font(&atlas, font_file, &font, &err), err.message);
    SlugVertex v[8];
    ASSERT_EQ(2u, slug_layout_text(&font, "D\nD", 0.0f, 0.0f, 100.0f, white, v, 2));
    float line = ((font.ascent - font.descent) + font.line_gap) * 100.0f;
    EXPECT_NEAR(v[0].pos[0], v[4].pos[0], 1e-4f);
    EXPECT_NEAR(v[0].pos[1] - line, v[4].pos[1], 1e-3f);
}
```

What each test checks:

- `BakesEveryPrintableCharacter`: 94 glyphs (95 characters minus the space), and prints the atlas size and the 'O''s bands.
- `TheOHasAHole`: in the middle of the 'O' coverage is 0; just inside its left side, it's 1. TrueType draws holes with contours in the opposite direction, so the nonzero rule from Lesson 23 handles them.
- `AgreesWithStbTruetypesRasterizer`: stb_truetype has its own rasterizer, written independently of Slug. At 32 pixels per em, it draws every character, and the test compares every pixel with Slug's coverage. The two use different filters, so they don't agree exactly, but the mean difference must be under 0.02.
- `KerningMovesThePen` and `ANewLineMovesDownOneLine` check the layout arithmetic against numbers read straight from the font.

The tests read the font from `third_party/fonts/`, relative to the current directory: `build.exe` runs the tests from the repository root.

Start `slug/slug_font.c` with the stb_truetype implementation and two stubs. The implementation must be in the stub too, because the rasterizer test calls stb_truetype directly:

```c file:slug/slug_font.c
#include "slug_font.h"

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4100 4244 4245 4701 4702)
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/stb/stb_truetype.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

bool slug_bake_font(SlugAtlas *atlas, const unsigned char *ttf, SlugFont *font, Error *err)
{
    (void)atlas;
    (void)ttf;
    (void)font;
    SET_ERROR(err, "slug_bake_font: not implemented");
    return false;
}

uint32_t slug_layout_text(const SlugFont *font, const char *text, float x, float y, float size,
                          const float color[4], SlugVertex *out, uint32_t max_quads)
{
    (void)font;
    (void)text;
    (void)x;
    (void)y;
    (void)size;
    (void)color;
    (void)out;
    (void)max_quads;
    return 0;
}
```

stb_truetype trips a few MSVC `/W4` warnings in its own code (unused parameters, conversions); the `#pragma` block silences them for that one include and no further.

In `build.c`, add the source to `SLUG_SOURCES` and the test to `COMPILE_TESTS`:

```c file:build.c
#define SLUG_SOURCES " slug\\slug.c slug\\slug_font.c"
```

```c file:build.c
	" memory_test\\slug_test.c"                 \
	" memory_test\\slug_font_test.c"            \
	SLUG_SOURCES
```

> [!failure] Red
> All five font tests fail at their first assertion:
> ```
> memory_test\slug_font_test.c:49: Failure
>   Expected : true
>     Actual : false
>    Message : slug_bake_font: not implemented
> [  FAILED  ] SlugFont.BakesEveryPrintableCharacter
> ...
> [  PASSED  ] 17 tests.
> ```

### 3.3 The code

Replace the two stubs with:

```c file:slug/slug_font.c
// Converts one glyph's outline to em-space quadratic curves. TrueType
// outlines are already quadratic: a line becomes { a, b, b } and a curve
// keeps its control point. Returns the curve count, or -1 if the outline
// has cubic curves or too many curves.
static int glyph_quads(const stbtt_fontinfo *info, int codepoint, float em, SlugQuad *out)
{
    stbtt_vertex *v = NULL;
    int n = stbtt_GetCodepointShape(info, codepoint, &v);
    int count = 0;
    float x = 0.0f;
    float y = 0.0f;
    for (int i = 0; i < n; ++i) {
        float nx = (float)v[i].x * em;
        float ny = (float)v[i].y * em;
        if (v[i].type == STBTT_vmove) {
            x = nx;
            y = ny;
            continue;
        }
        if ((v[i].type == STBTT_vcubic) || (count == SLUG_MAX_GLYPH_CURVES)) {
            count = -1;
            break;
        }
        SlugPoint p1 = { .x = x, .y = y };
        SlugPoint p3 = { .x = nx, .y = ny };
        SlugPoint p2 = p3;
        if (v[i].type == STBTT_vcurve) {
            p2 = (SlugPoint){ .x = (float)v[i].cx * em, .y = (float)v[i].cy * em };
        }
        // A zero-length line adds nothing; stb_truetype emits one when a
        // contour already ends at its start.
        if ((p1.x != p3.x) || (p1.y != p3.y) || (p2.x != p3.x) || (p2.y != p3.y)) {
            out[count] = (SlugQuad){ .p1 = p1, .p2 = p2, .p3 = p3 };
            count += 1;
        }
        x = nx;
        y = ny;
    }
    stbtt_FreeShape(info, v);
    return count;
}

bool slug_bake_font(SlugAtlas *atlas, const unsigned char *ttf, SlugFont *font, Error *err)
{
    stbtt_fontinfo info;
    if (stbtt_InitFont(&info, ttf, stbtt_GetFontOffsetForIndex(ttf, 0)) == 0) {
        SET_ERROR(err, "slug_bake_font: not a TrueType font");
        return false;
    }
    // Font units per em -> em units: 1 / unitsPerEm.
    float em = stbtt_ScaleForMappingEmToPixels(&info, 1.0f);

    int ascent;
    int descent;
    int line_gap;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);
    font->ascent = (float)ascent * em;
    font->descent = (float)descent * em;
    font->line_gap = (float)line_gap * em;
    font->glyph_count = 0;

    SlugAtlas before = *atlas;
    static SlugQuad quads[SLUG_MAX_GLYPH_CURVES];
    for (int c = 0; c < SLUG_CHAR_COUNT; ++c) {
        int codepoint = SLUG_FIRST_CHAR + c;
        int advance;
        int bearing;
        stbtt_GetCodepointHMetrics(&info, codepoint, &advance, &bearing);
        font->advance[c] = (float)advance * em;
        for (int d = 0; d < SLUG_CHAR_COUNT; ++d) {
            font->kern[c][d] = (float)stbtt_GetCodepointKernAdvance(&info, codepoint, SLUG_FIRST_CHAR + d) * em;
        }

        font->outline[c] = SLUG_NO_OUTLINE;
        int count = glyph_quads(&info, codepoint, em, quads);
        if (count < 0) {
            SET_ERROR(err, "slug_bake_font: '%c' has cubic curves or more than %d curves", codepoint,
                      SLUG_MAX_GLYPH_CURVES);
            *atlas = before;
            return false;
        }
        if (count == 0) {
            continue;  // a space: an advance and no outline
        }
        uint32_t h = slug_choose_bands(quads, (uint32_t)count, true);
        uint32_t v = slug_choose_bands(quads, (uint32_t)count, false);
        SlugGlyph *glyph = &font->glyphs[font->glyph_count];
        if (!slug_add_glyph(atlas, quads, (uint32_t)count, h, v, glyph, err)) {
            *atlas = before;
            return false;
        }
        font->outline[c] = (uint16_t)font->glyph_count;
        font->glyph_count += 1;
    }
    return true;
}

uint32_t slug_layout_text(const SlugFont *font, const char *text, float x, float y, float size,
                          const float color[4], SlugVertex *out, uint32_t max_quads)
{
    uint32_t quads = 0;
    float pen_x = x;
    float pen_y = y;
    int previous = -1;
    for (const char *p = text; *p != '\0'; ++p) {
        if (*p == '\n') {
            pen_x = x;
            pen_y -= ((font->ascent - font->descent) + font->line_gap) * size;
            previous = -1;
            continue;
        }
        int c = (int)(unsigned char)*p - SLUG_FIRST_CHAR;
        if ((c < 0) || (c >= SLUG_CHAR_COUNT)) {
            c = '?' - SLUG_FIRST_CHAR;
        }
        if (previous >= 0) {
            pen_x += font->kern[previous][c] * size;
        }
        uint16_t row = font->outline[c];
        if ((row != SLUG_NO_OUTLINE) && (quads < max_quads)) {
            slug_glyph_vertices(&font->glyphs[row], pen_x, pen_y, size, color, &out[quads * 4]);
            quads += 1;
        }
        pen_x += font->advance[c] * size;
        previous = c;
    }
    return quads;
}
```

What it does, in order:

- **`glyph_quads`** walks the vertices, keeping the pen position. A line becomes { p1, p3, p3 } and a curve keeps its control point. A contour that already ends where it started gets a zero-length closing line from stb_truetype, which would only waste texels, so it's dropped. Cubic curves are refused.
- **`slug_bake_font`** reads the metrics, then for each character its advance, its kerning against every other character, and its curves. A character with no curves (the space) gets an advance and no glyph. The rest get band counts from `slug_choose_bands` and go into the atlas. If any glyph fails, the atlas is put back as it was (`*atlas = before`), so a failed font leaves no half-baked glyphs behind.
- **`slug_layout_text`** moves a pen along the baseline: kerning with the previous character, the glyph's quad at the pen, then the advance. A newline moves the pen back to `x` and down by ascent − descent + line gap. A character outside printable ASCII is drawn as '?'.

> [!success] Green
> ```
>   2418 curve texels, 10575 band texels, ascent 0.989746 descent -0.285156 gap 0.000000
>   O: bounds (0.051758 -0.009766)-(0.808594 0.709961) bands 10 x 13
>   36777 pixels at 32 px: mean error 0.0072, worst 0.270 in 'D'
> [  PASSED  ] 22 tests.
> ```
> The whole font is 2,418 curve texels and 10,575 band texels: 38 KB of curves and 41 KB of bands, for text at every size. The worst pixel differs by 0.27 because stb_truetype's rasterizer computes exact area coverage while Slug's two-ray box filter approximates it; at a sharp corner the two can differ by about a quarter.

## 4. The text demo

Replace `slug/slug_demo.c` with:

```c file:slug/slug_demo.c
// Text drawn by Slug, from a font baked at startup. Scroll to zoom.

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

#include "slug_font.h"

#define CURVE_TEXELS (SLUG_TEXTURE_WIDTH * 4)
#define BAND_TEXELS (SLUG_TEXTURE_WIDTH * 8)
#define MAX_QUADS 4096

static float curve_texels[CURVE_TEXELS][4];
static uint16_t band_texels[BAND_TEXELS][2];
static unsigned char font_file[1 << 20];
static SlugFont font;
static SlugVertex vertices[MAX_QUADS * 4];
static uint16_t indices[MAX_QUADS * 6];

typedef struct SlugParams {
    float matrix[4][4];  // rows of the object-to-clip matrix
    float viewport[4];   // width and height in pixels, then unused
} SlugParams;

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

static bool read_binary_file(const char *path, unsigned char *buffer, size_t capacity)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        printf("slug_demo: can't open %s; run from the repository root\n", path);
        return false;
    }
    size_t size = fread(buffer, 1, capacity, file);
    fclose(file);
    return (size > 0) && (size < capacity);
}

// Rows needed for `texels` texels in a SLUG_TEXTURE_WIDTH-wide texture.
static int texture_rows(uint32_t texels)
{
    return (int)((texels + SLUG_TEXTURE_WIDTH - 1) / SLUG_TEXTURE_WIDTH);
}

static struct {
    sg_pipeline pipeline;
    sg_bindings bindings;
    int index_count;
    float zoom;      // window pixels per object unit
    float origin_x;  // the object point at the window's bottom-left corner
    float origin_y;
} state = { .zoom = 1.0f };

static sg_shader make_slug_shader(void)
{
    char *vertex_source = read_text_file("third_party/slug/SlugVertexShader.hlsl");
    char *pixel_source = read_text_file("third_party/slug/SlugPixelShader.hlsl");
    if (vertex_source == NULL || pixel_source == NULL) {
        free(vertex_source);
        free(pixel_source);
        return (sg_shader){ 0 };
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
    return shader;
}

static void init(void)
{
    sg_setup(&(sg_desc){
        .environment = sglue_environment(),
        .logger.func = slog_func,
    });

    SlugAtlas atlas = { .curves = curve_texels, .curve_count = 0, .curve_capacity = CURVE_TEXELS, .bands = band_texels, .band_count = 0, .band_capacity = BAND_TEXELS };
    Error err = { 0 };
    if (!read_binary_file("third_party/fonts/Audiowide-Regular.ttf", font_file, sizeof(font_file))) {
        sapp_quit();
        return;
    }
    if (!slug_bake_font(&atlas, font_file, &font, &err)) {
        printf("slug_demo: %s\n", err.message);
        sapp_quit();
        return;
    }
    printf("slug_demo: %u glyphs in %u curve texels and %u band texels\n", font.glyph_count,
           atlas.curve_count, atlas.band_count);

    sg_shader shader = make_slug_shader();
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

    const float gold[4] = { 1.0f, 0.8f, 0.2f, 1.0f };
    const float white[4] = { 0.92f, 0.94f, 1.0f, 1.0f };
    const float grey[4] = { 0.6f, 0.65f, 0.75f, 1.0f };
    uint32_t quads = 0;
    quads += slug_layout_text(&font, "SLUG", 40.0f, 470.0f, 96.0f, gold, &vertices[quads * 4], MAX_QUADS - quads);
    quads += slug_layout_text(&font, "Glyphs drawn from their curves, on the GPU.", 40.0f, 400.0f, 28.0f, white,
                              &vertices[quads * 4], MAX_QUADS - quads);
    quads += slug_layout_text(&font,
                              "The quick brown fox jumps over the lazy dog. 0123456789\n"
                              "Scroll to zoom: the edges stay sharp at every size.",
                              40.0f, 340.0f, 16.0f, grey, &vertices[quads * 4], MAX_QUADS - quads);
    quads += slug_layout_text(&font, "9 px: still the same data.", 40.0f, 270.0f, 9.0f, grey,
                              &vertices[quads * 4], MAX_QUADS - quads);
    for (uint32_t q = 0; q < quads; ++q) {
        uint16_t v = (uint16_t)(q * 4);
        uint16_t *out = &indices[q * 6];
        out[0] = v;
        out[1] = (uint16_t)(v + 1);
        out[2] = (uint16_t)(v + 2);
        out[3] = v;
        out[4] = (uint16_t)(v + 2);
        out[5] = (uint16_t)(v + 3);
    }
    state.bindings.vertex_buffers[0] = sg_make_buffer(&(sg_buffer_desc){
        .data = { vertices, quads * 4 * sizeof(SlugVertex) },
    });
    state.bindings.index_buffer = sg_make_buffer(&(sg_buffer_desc){
        .usage.index_buffer = true,
        .data = { indices, quads * 6 * sizeof(uint16_t) },
    });

    int curve_rows = texture_rows(atlas.curve_count);
    int band_rows = texture_rows(atlas.band_count);
    sg_image curves = sg_make_image(&(sg_image_desc){
        .width = SLUG_TEXTURE_WIDTH,
        .height = curve_rows,
        .pixel_format = SG_PIXELFORMAT_RGBA32F,
        .data = { curve_texels, (size_t)curve_rows * SLUG_TEXTURE_WIDTH * sizeof(curve_texels[0]) },
    });
    sg_image bands = sg_make_image(&(sg_image_desc){
        .width = SLUG_TEXTURE_WIDTH,
        .height = band_rows,
        .pixel_format = SG_PIXELFORMAT_RG16UI,
        .data = { band_texels, (size_t)band_rows * SLUG_TEXTURE_WIDTH * sizeof(band_texels[0]) },
    });
    state.bindings.views[0] = sg_make_view(&(sg_view_desc){ .texture.image = curves });
    state.bindings.views[1] = sg_make_view(&(sg_view_desc){ .texture.image = bands });
    state.index_count = (int)(quads * 6);
}

static void frame(void)
{
    // init() sets index_count last; 0 means it failed and asked to quit.
    if (state.index_count == 0) {
        return;
    }
    float width = sapp_widthf();
    float height = sapp_heightf();
    // Object space is pixels with y up. Window pixel = (object - origin) * zoom,
    // and clip = (2 * window pixel / size) - 1.
    float sx = (2.0f * state.zoom) / width;
    float sy = (2.0f * state.zoom) / height;
    SlugParams params = {
        .matrix = {
            { sx, 0.0f, 0.0f, -(sx * state.origin_x) - 1.0f },
            { 0.0f, sy, 0.0f, -(sy * state.origin_y) - 1.0f },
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

static void event(const sapp_event *e)
{
    if (e->type == SAPP_EVENTTYPE_MOUSE_SCROLL) {
        // Keep the object point under the mouse where it is.
        float mouse_x = e->mouse_x;
        float mouse_y = sapp_heightf() - e->mouse_y;  // sokol's y goes down
        float point_x = state.origin_x + (mouse_x / state.zoom);
        float point_y = state.origin_y + (mouse_y / state.zoom);
        state.zoom *= (e->scroll_y > 0.0f) ? 1.1f : (1.0f / 1.1f);
        state.origin_x = point_x - (mouse_x / state.zoom);
        state.origin_y = point_y - (mouse_y / state.zoom);
    }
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
        .event_cb = event,
        .cleanup_cb = cleanup,
        .width = 800,
        .height = 600,
        .window_title = "slug",
        .logger.func = slog_func,
    };
}
```

What changed from Lesson 23:

- **The atlas is bigger and the textures are only as tall as they need to be.** The font needs 2,418 curve texels and 10,575 band texels. The arrays are 4 and 8 rows; `texture_rows` rounds each count up to whole rows, and the image's `.data` gives exactly that many rows. sokol checks that the data size matches width × height × texel size, so `SG_RANGE` of the whole array would be refused.
- **The vertices are built by layout.** Each `slug_layout_text` call appends quads and returns how many; `MAX_QUADS` is 4,096, so the largest index, 16,383, fits in 16 bits. The vertex and index buffers get only the quads written.
- **Zoom.** Object space is still pixels, but the matrix now scales by `zoom` around `origin`: window pixel = (object − origin) × zoom, and clip = 2 × window pixel / size − 1. Multiplied out, row 0 is (2 zoom / width, 0, 0, −(2 zoom / width) × origin x − 1), and the same for y. The scroll handler zooms by 10% per notch and moves the origin so that the object point under the mouse stays under the mouse: it computes that point before the zoom, then solves for the origin that puts it back. sokol's mouse y goes down, so it's flipped first.

Nothing in the glyph data changes when you zoom. The pixel shader measures pixels per em with `fwidth`, so its filter is always one pixel wide, and the vertex shader's dilation is recomputed from the new matrix, so the border is always half a pixel. That's the point of Slug: one copy of the curves, sharp at any scale.

> [!success] Green
> Save, and run `out\slug_demo.exe`. The terminal prints `slug_demo: 94 glyphs in 2418 curve texels and 10575 band texels`. The window shows "SLUG" in gold, 96 pixels per em, then a 28-pixel white line, two 16-pixel grey lines, and a 9-pixel line. Point at the 9-pixel line and scroll up about 23 notches, a 9× zoom: its letters are as sharp and smooth as the 96-pixel ones.

## 5. When it doesn't work

- **`slug_demo: can't open third_party/fonts/Audiowide-Regular.ttf; run from the repository root`**: the working directory is wrong, or §1's download is missing.
- **The demo closes with no message**: `read_binary_file` also returns false for an empty file and for a file of 1 MB or more, which fills `font_file`. Check the file's size, and raise `font_file`'s size if you use a bigger font.
- **`slug_demo: slug_bake_font: '...' has cubic curves or more than 1024 curves`**: a CFF font. Use a `glyf` font, or convert cubics as in Lesson 25.
- **`slug_add_glyph: the curve texture is full (16384 texels)`** (or the band texture): a font with more glyphs. Raise `CURVE_TEXELS` or `BAND_TEXELS` in both the demo and the test; each extra row is 64 KB of curves or 16 KB of bands.
- **Every font test fails at `ASSERT_NE((size_t)0, read_font())`**: the font isn't at `third_party/fonts/Audiowide-Regular.ttf` relative to where the tests ran. `build.exe` must run from the repository root.

## Predict, then check

1. Lay out "AV" and "DX". Audiowide has no kerning for "AV"; what does `font.kern` hold for that pair? Is that a bug in the baking?
2. Change the 16-pixel lines to 20 pixels. Audiowide's capital letters are 1,434 font units tall (its `OS/2` table's `sCapHeight`) out of 2,048. How tall are they in pixels at 20? Slug's README suggests choosing sizes where that's a whole number, so the tops and bottoms of capitals land on pixel edges. What size is the smallest that does it exactly for Audiowide, and is "almost a whole number" good enough?
3. Force every glyph to 1 × 1 bands. Do the tests still pass? Does the demo look different? What would you measure to see the difference?

## What you proved

**Tested in this lesson:** the band chooser picks the expected counts for a square and a ring; every printable character of Audiowide bakes; the 'O' has a hole; Slug agrees with stb_truetype's independent rasterizer at 32 pixels per em to a mean of 0.0072 over 36,777 pixels; and kerning and line breaks move the pen by the font's own numbers.

**What I verified, and what I didn't:** I ran both red stages and both green stages, with MSVC `/std:c11 /W4` and clang `-std=c99 -Wall -Wextra`, with no warnings; the outputs above are copied from those runs. I downloaded every file from the URLs in §1 and compared them byte for byte with the tested copies. I built and ran the demo, took a screenshot, and zoomed 9× into the 9-pixel line. The predictions were not run.

## Sources and further reading

- Sean Barrett, [stb_truetype.h](https://github.com/nothings/stb/blob/master/stb_truetype.h): the comments at the top explain font units, `stbtt_GetCodepointShape`, and the metrics.
- Astigmatic, [Audiowide](https://fonts.google.com/specimen/Audiowide), under the [SIL Open Font License](https://openfontlicense.org/).
- Microsoft, [TrueType reference: glyf table](https://learn.microsoft.com/typography/opentype/spec/glyf): quadratic outlines and implied on-curve points.
- Eric Lengyel, [Slug README, "Tips and Tricks"](https://github.com/EricLengyel/Slug): choosing band counts, sharing identical bands (an optimization this lesson leaves out), and aligning capitals to the pixel grid.
