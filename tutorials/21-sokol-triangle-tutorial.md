# 21 · A window and a triangle with sokol

> [!info] What you'll accomplish
> 📦 **Vendor** four sokol headers, pinned to one commit, under `third_party/sokol/`.
>
> 🪟 **Open** a window and draw one triangle with sokol_app and sokol_gfx on Direct3D 11, with HLSL compiled at runtime.
>
> 🏗️ **Build** it on every save, next to the tests, and learn the four ways it fails.

**Prerequisites.** Lesson [00](00-bootstrap-tutorial.md): `devenv` running, and a `build.c` that compiles and runs the tests. From Lesson 23 on, Slug also uses `error.h`, which is already at the repository root. Nothing else. Lessons 21–25 are a separate track: you can do them right after Lesson 00, in the middle of Lesson 01, or after Lesson 20.

## Where this fits

You want to draw text and icons with **Slug**, the GPU curve renderer whose patent Eric Lengyel dedicated to the public domain in March 2026. Slug runs in a pixel shader, so the first thing you need is a window and a GPU pipeline. That's this lesson. The Slug track is five lessons, each ending with something on screen:

| Lesson | On screen | What you learn |
| --- | --- | --- |
| **21** (this one) | a colored triangle | sokol: window, buffers, shaders, pipeline, draw |
| [22](22-slug-first-glyph-tutorial.md) | a triangle drawn by Slug from curve data you write by hand | what Slug's two textures and five vertex attributes hold |
| [23](23-how-slug-works-tutorial.md) | the triangle and a ring, from a tested builder | every line of Slug's shaders, ported to C and tested |
| [24](24-slug-text-tutorial.md) | text at every size, zoomable | fonts are already Slug's curves; bands; layout and kerning |
| [25](25-slug-svg-tutorial.md) | an SVG icon with colored layers | cubic to quadratic curves, layers, the even-odd rule |

**One platform, for now.** sokol picks a graphics API per platform: Direct3D 11 on Windows, Metal on macOS, OpenGL or Vulkan on Linux. Shaders have to be written for that API. Slug's reference shaders are HLSL, the Direct3D language, so this track uses Direct3D 11 and gives sokol the HLSL source directly, which it compiles at runtime. That's the Windows prototype. For other platforms you'd translate the shaders to the GLSL dialect that sokol's shader compiler, [sokol-shdc](https://github.com/floooh/sokol-tools), reads, and it would emit HLSL, Metal, and GLSL from one source. Everything outside the shaders and the `SOKOL_D3D11` line is already portable C99.

**sokol lives in the window programs, not the engine.** sokol_gfx keeps its state in `static` variables in the file that defines `SOKOL_IMPL` (`static _sg_state_t _sg;` in `sokol_gfx.h`). A DLL that gets unloaded on every reload would lose its GPU objects. The programs in this track are standalone `.exe` files, so that doesn't matter yet. When the engine draws, the host will own sokol and the engine will hand it data.

Here is every file this lesson touches:

| File | What changes | Compiled into |
| --- | --- | --- |
| `third_party/sokol/sokol_app.h`, `sokol_gfx.h`, `sokol_glue.h`, `sokol_log.h`, `LICENSE` | downloaded | `triangle.exe` |
| `slug/triangle.c` | new: the whole program | `triangle.exe` |
| `build.c` | compiles `triangle.exe` after the tests pass | `build.exe` |
| `devenv.c` | watches `slug/` | `devenv.exe` |

## 1. Vendor sokol

sokol is a set of single-file C libraries by Andre Weissflog, under the zlib license. You need four of them:

- `sokol_app.h` opens the window, runs the frame loop, and delivers input events.
- `sokol_gfx.h` wraps the graphics API: buffers, images, shaders, pipelines, passes.
- `sokol_glue.h` connects the two: it tells sokol_gfx about sokol_app's window and swapchain.
- `sokol_log.h` prints sokol's errors and warnings.

sokol changes often, and its API changed shape in 2025. Pin the commit these lessons were tested with. From the repository root, in PowerShell:

```powershell
New-Item -ItemType Directory -Force third_party\sokol | Out-Null
$sokol = "https://raw.githubusercontent.com/floooh/sokol/53d67d8a17025a75110f77acc805bfbba05e8e80"
foreach ($f in "sokol_app.h", "sokol_gfx.h", "sokol_glue.h", "sokol_log.h", "LICENSE") {
    Invoke-WebRequest "$sokol/$f" -OutFile "third_party\sokol\$f"
}
Get-ChildItem third_party\sokol | Select-Object Name, Length
```

Expected sizes: `sokol_app.h` 608,000 bytes, `sokol_gfx.h` 1,454,888, `sokol_glue.h` 7,516, `sokol_log.h` 11,950, `LICENSE` 897. A different size means a different commit or a failed download: open the file and check that it starts with C, not with an HTML error page.

## 2. The program

Make a `slug/` folder at the repository root, and put this in `slug/triangle.c`:

```c file:slug/triangle.c
// One window, one triangle: the smallest program that proves sokol, D3D11,
// and runtime HLSL compilation all work on this machine.

#define SOKOL_IMPL
#define SOKOL_D3D11
#include "../third_party/sokol/sokol_app.h"
#include "../third_party/sokol/sokol_gfx.h"
#include "../third_party/sokol/sokol_log.h"
#include "../third_party/sokol/sokol_glue.h"

static const char *vertex_source =
    "struct VsIn  { float2 position : POSITION; float4 color : COLOR; };\n"
    "struct VsOut { float4 color : COLOR; float4 position : SV_Position; };\n"
    "VsOut main(VsIn i)\n"
    "{\n"
    "    VsOut o;\n"
    "    o.position = float4(i.position, 0.0, 1.0);\n"
    "    o.color = i.color;\n"
    "    return o;\n"
    "}\n";

static const char *pixel_source =
    "float4 main(float4 color : COLOR) : SV_Target\n"
    "{\n"
    "    return color;\n"
    "}\n";

static struct {
    sg_pipeline pipeline;
    sg_bindings bindings;
} state;

static void init(void)
{
    sg_setup(&(sg_desc){
        .environment = sglue_environment(),
        .logger.func = slog_func,
    });

    // x, y in clip space (-1..1, y up), then r, g, b, a.
    const float vertices[] = {
         0.0f,  0.5f,   1.0f, 0.0f, 0.0f, 1.0f,
         0.5f, -0.5f,   0.0f, 1.0f, 0.0f, 1.0f,
        -0.5f, -0.5f,   0.0f, 0.0f, 1.0f, 1.0f,
    };
    state.bindings.vertex_buffers[0] = sg_make_buffer(&(sg_buffer_desc){
        .data = SG_RANGE(vertices),
    });

    sg_shader shader = sg_make_shader(&(sg_shader_desc){
        .vertex_func.source = vertex_source,
        .fragment_func.source = pixel_source,
        .attrs = {
            [0] = { .hlsl_sem_name = "POSITION" },
            [1] = { .hlsl_sem_name = "COLOR" },
        },
    });

    state.pipeline = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = shader,
        .layout.attrs = {
            [0] = { .format = SG_VERTEXFORMAT_FLOAT2 },
            [1] = { .format = SG_VERTEXFORMAT_FLOAT4 },
        },
    });
}

static void frame(void)
{
    sg_begin_pass(&(sg_pass){
        .action.colors[0] = {
            .load_action = SG_LOADACTION_CLEAR,
            .clear_value = { 0.1f, 0.1f, 0.12f, 1.0f },
        },
        .swapchain = sglue_swapchain(),
    });
    sg_apply_pipeline(state.pipeline);
    sg_apply_bindings(&state.bindings);
    sg_draw(0, 3, 1);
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
        .window_title = "triangle",
        .logger.func = slog_func,
    };
}
```

What each part does, in the order it runs:

- **`#define SOKOL_IMPL` and `#define SOKOL_D3D11`.** Each sokol header is a declaration header until a file defines `SOKOL_IMPL` before including it. Then it also contains the implementation. Exactly one `.c` file per program may do this. `SOKOL_D3D11` picks the backend; it's the only line in this file that names Direct3D.
- **`sokol_main` instead of `main`.** sokol_app defines `main` (or `WinMain`) itself, sets up the window, and calls your `sokol_main` to ask for the window's size, title, and callbacks. It then calls `init` once, `frame` once per display refresh, and `cleanup` when the window closes.
- **`sg_setup`.** Starts sokol_gfx on the device sokol_app created; `sglue_environment()` is how it finds that device.
- **The vertex buffer.** Three vertices of six floats each: a position in *clip space*, where the window spans −1 to 1 in both x and y, with y up, and an RGBA color. `sg_make_buffer` copies them to the GPU once. A buffer made with `.data` can't change later, which is what you want here.
- **The shader.** Two HLSL functions, both called `main`: the vertex shader runs once per vertex and returns its clip-space position; the pixel shader runs once per covered pixel and returns its color. sokol hands the source to `d3dcompiler_47.dll`, which ships with Windows, when you call `sg_make_shader`. In D3D11, vertex attributes are matched to shader inputs by **semantic**, the name after the colon: attribute 0 is `POSITION` and attribute 1 is `COLOR` because `.attrs` says so.
- **The pipeline.** Everything about a draw that isn't data: the shader, and how to read the vertex buffer (`FLOAT2` then `FLOAT4`, so 24 bytes per vertex; sokol computes the stride). Culling is off and depth testing is off by default.
- **`frame`.** Every frame begins a pass on the window's swapchain and clears it, binds the pipeline and the buffer, draws 3 vertices, and ends the pass. `sg_commit` presents the frame.

The color arrives at the pixel shader **interpolated**: a pixel halfway between the red and green corners gets half of each. That's the rasterizer's job, and you'll see it as the blend across the triangle.

## 3. Build it on every save

First build it once by hand, to see it work before involving the builder. Open the **x64 Native Tools PowerShell for VS** (the shortcut is in the repository root) and run, from the repository root:

```powershell
cl /nologo /std:c11 /W4 /Zi /Od /Fo:out\ /Fd:out\ /Fe:out\triangle.exe slug\triangle.c
out\triangle.exe
```

No `link` libraries on the command line: sokol_app adds the Direct3D and Windows libraries itself, with `#pragma comment(lib, ...)`.

> [!success] Green
> An 800 × 600 window titled `triangle`: a dark grey background and a triangle with a red top corner, a green bottom-right corner, and a blue bottom-left corner, the colors blending across it. Close the window to end the program.

Now make the builder do it. In `build.c`, add the command next to `COMPILE_TESTS`:

```c file:build.c
#define COMPILE_TRIANGLE                         \
	"cl /nologo /std:c11 /W4 /Zi /Od"            \
	" /Fo:out\\ /Fd:out\\ /Fe:out\\triangle.exe" \
	" slug\\triangle.c"
```

and run it after the tests pass, before `return 0;`:

```c file:build.c
	// ... existing: compile the tests, run them, return 1 if either fails ...

	if (system(COMPILE_TRIANGLE) != 0) {
		printf("build: compiling the triangle failed\n");
		return 1;
	}
```

The tests come first on purpose: a red test stops the build before it gets to the window program. If you're in the middle of Lesson 01 with a test red on purpose, the window program won't rebuild until that test is green; build it by hand with the `cl` line above in the meantime. If you've done Lesson 01 §6, where `build.c` switches from `system()` to `run_process`, call the program the same way the tests are called.

Then add `"slug"` to the `directories` array in `devenv.c`, so a save in `slug/` triggers a build. `devenv` only notices the extensions `is_source` accepts: `.c` and `.h` in Lesson 00, more after Lessons 04 and 20. Everything in `slug/` is `.c` or `.h`. If you've done Lesson 19, add `"slug"` to `everything` and raise its `.count`; after Lesson 20 that set already fills all 4 slots, so also raise `MAX_DIRECTORIES` to 5, or MSVC stops at `error C2078: too many initializers`. Restart `devenv` once, since it can't rebuild itself.

> [!success] Green
> Save `slug/triangle.c`. `devenv` prints the test results, then `triangle.c`, then `=== PASS ===`. Run `out\triangle.exe` from the repository root in a second terminal and the same window opens.

## 4. When it doesn't work

Every one of these was produced on purpose while testing this lesson.

- **`LINK : fatal error LNK1168: cannot open out\triangle.exe for writing`**: the window is still open. Windows doesn't let anything replace a running program. Close the window, save again. You'll hit this every time you save with the window open; the reload pipeline of Lessons 14 and 18 avoids it for the engine, but these demo programs don't need that.
- **`D3D11_SHADER_COMPILATION_FAILED`**, followed by a line from the HLSL compiler such as `Shader@0x...(7,15-22): error X3018: invalid subscript 'colour'`: a mistake in the shader source. `(7,15-22)` is line 7, columns 15 to 22, of the shader string, not of the `.c` file. sokol then panics with `VALIDATE_PIPELINEDESC_SHADER` because the pipeline has no valid shader. Read the first error, not the last.
- **`D3D11_CREATE_INPUT_LAYOUT_FAILED: CreateInputLayout() failed`**, then a panic in `sg_apply_pipeline`: an `.hlsl_sem_name` doesn't match the shader. `"COLOUR"` instead of `"COLOR"` does it.
- **`cannot open include file: '../third_party/sokol/sokol_app.h'`**: the headers aren't where §1 put them, or `triangle.c` isn't in `slug/`. The path is relative to the `.c` file.
- **The window opens and closes at once**: run it from a terminal to see sokol's message. Every sokol error starts with `[sg]` or `[sapp]` and names itself: search `sokol_gfx.h` for the name, and the comment there explains it.

## Predict, then check

1. Swap the second and third vertices, so they go counterclockwise. Is the triangle still drawn? (The pipeline's cull mode is its default.)
2. Change the top vertex's x from `0.0f` to `2.0f`. Where does the triangle go, and what happens to the part outside the window?
3. Change every alpha from `1.0f` to `0.0f`. Does the triangle become transparent? What would the pipeline need for alpha to matter? (Lesson 22's pipeline has it.)

## What you proved

**Tested in this lesson:** sokol 53d67d8, Direct3D 11, and runtime HLSL compilation work on this machine; the builder builds a window program after the tests pass; and you've seen each of its failures once.

**What I verified, and what I didn't:** I built `triangle.c` with MSVC (`/std:c11 /W4`) and with clang (`-std=c99 -Wall -Wextra`), ran it, and captured the window: the triangle described in §3. The errors in §4 were produced by changing the program and are quoted from the output. The `build.c` lines were run in a scratch builder with the same shape as yours; your `devenv.c` change wasn't run.

## Sources and further reading

- Andre Weissflog, [sokol](https://github.com/floooh/sokol). Each header begins with its own manual: read the top of `sokol_gfx.h` for resources, pipelines, and passes, and the comment above `sg_shader_desc` for how D3D11 shaders and semantics are described.
- Andre Weissflog, [sokol-tools](https://github.com/floooh/sokol-tools): `sokol-shdc`, for when the shaders need to run on more than Direct3D.
- Microsoft, [Semantics (HLSL)](https://learn.microsoft.com/windows/win32/direct3dhlsl/dx-graphics-hlsl-semantics): how `POSITION`, `COLOR`, and `SV_Position` connect stages.
