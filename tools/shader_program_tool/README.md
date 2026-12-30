# Custom filters with shader_program_tool

The tool translates one GLSL vertex and fragment pair into a C++ program for TGFX.
It runs on the build machine. Your application links the generated code and the TGFX SDK.
The example halves the RGB values of a premultiplied image and preserves its alpha.

## Migrate an existing RuntimeEffect

Rebuild TGFX and its C++ consumers together, including libraries that pass
`RenderPipelineDescriptor` across a binary boundary. Regenerate both shader binding
files with the host tool from the same build. The following public types have
changed layout, so mixing old binaries with new headers breaks binary compatibility
even when both builds report the same TGFX version.

- `ShaderModuleDescriptor` adds the native payload format, binary data, uniform
  slots, sample mask metadata, the desktop GLSL input map `glAttributeNames` and
  the GL winding flag `glFlipFrontFace`.
- `VertexBufferLayout` adds `shaderLocations` for explicit vertex input locations.
- `GPULimits` adds `maxVertexAttributes`, `maxVertexSamplers` and
  `maxInterStageLocations`. A zero location limit means the backend does not
  report that bound. A zero vertex sampler limit prohibits vertex sampling.
  A negative value falls back to `maxSamplersPerShaderStage`. A sampler visible
  to both stages counts against both limits.

| Backend | Payload accepted by `createShaderModule()` |
| --- | --- |
| OpenGL | GLSL source |
| Metal | MSL source or metallib |
| Vulkan | SPIR-V binary |
| WebGPU | WGSL source |
| D3D12 | HLSL source or DXBC |

If you set only `ShaderModuleDescriptor::code` and `stage`, your C++ still compiles,
but only OpenGL accepts GLSL. Other backends return a null module. Keep your
`RuntimeEffect` and draw commands. Move the GLSL pair into files and replace the
two `createShaderModule()` calls and manual binding layout with generated code.

For example, try the repository's CornerPin effect from `test/runtime_effects/`.
Run the check separately to catch mismatched varyings before pipeline creation.

```sh
shader_program_tool CornerPin.vert CornerPin.frag --check
shader_program_tool CornerPin.vert CornerPin.frag --out-dir build/generated
```

Compile `CornerPinShader.cpp` and include `CornerPinShader.h`, or use
[`tgfx_add_shader`](#add-a-shader-to-an-existing-cmake-target) for generation and compilation.
In the pipeline factory, let `Setup` fill the modules, entry points and bindings.

```cpp
tgfx::RenderPipelineDescriptor descriptor = {};
if (!CornerPinShader::Setup(gpu, &descriptor)) {
  return nullptr;
}
// Keep the existing vertex layouts, color attachments and multisample state.
```

At draw time, replace `setTexture(0, inputTexture, sampler)` with
`setTexture(CornerPinShader::Textures::sTexture, inputTexture, sampler)`.
For uniform blocks, use the generated struct and `Uniforms` slot as in Gain below.

For runtime-generated GLSL, prebuild the variants you can enumerate or supply
backend-native modules yourself. Set `format` and supply text in `code`
or compiled bytes in `binaryData`. Each fragment input needs a matching vertex output.
Native backends may accept unused vertex outputs or report errors asynchronously.
A non-null pipeline alone no longer guarantees that the varying declarations match. On Metal,
a custom fragment module using a non-default sample mask must implement the
`MultisampleDescriptor` mask contract and set `sampleMaskOutput`. Generated programs
handle this automatically.

### Map vertex inputs

For two attributes at locations 2 and 5, in that order, set
`layout.shaderLocations = {2, 5};`. Each nonempty list must have one entry per
attribute. An empty list uses each attribute's zero-based position across all
buffers. Explicit locations replace those positions without changing the count.
For example, the next buffer's first implicit location would be 2, which collides
with the first input. Set it explicitly to a free location such as 6. Each numeric
location must be unique and below `maxVertexAttributes` when reported.

OpenGL matches attributes by name if all lists are empty. With explicit locations,
generated desktop GLSL 150 uses `glAttributeNames` to bind the translated input
names before linking. Supply a slot for each column of a matrix and each array
element. The tool rejects vertex input `component` qualifiers for desktop GLSL
and D3D12. Give each input a distinct location when targeting either backend.

Generated WebGPU setup checks the required vertex and
inter-stage location ranges against reported limits. D3D12 checks the number
of active input elements after matching sparse `TEXCOORD` indices.

### Check the vertex buffer format

Attributes are packed in declaration order. Their combined byte width must fit
within the stride. WebGPU also requires a stride divisible by four and each
attribute offset aligned to the smaller of four bytes and the attribute width.

| Backend | Vertex formats supported by the mapping |
| --- | --- |
| OpenGL and Metal | All 16 TGFX formats have mappings. |
| Vulkan | Each of the 16 requires vertex buffer support for the corresponding device format. |
| WebGPU (Emscripten 4.0.15) | All except `Half`, `Half3`, `UByteNormalized` and `UByte3Normalized`. |
| D3D12 | Active inputs require device support. `Half3` and `UByte3Normalized` have no exact mapping. |

For example, moving from `Half3` to `Half4` requires writing eight bytes per
attribute instead of six. Repack the buffer, adjust the stride and update the
shader input to match. Changing the format enum alone can read into the next field.

## Build the example

Use the host package that accompanies your SDK. From the host package's installation
prefix, build the filter as a C++17 static library with CMake 3.13 or newer.

```sh
cmake -S share/shader_program_tool/example -B build/gain -DTGFX_SDK_ROOT=/path/to/sdk
cmake --build build/gain --config Release
```

The example expects SDK headers under `include/` and a TGFX library under `lib/`.
For other layouts, pass `-DTGFX_INCLUDE_DIR=/path/to/include` and
`-DTGFX_LIBRARY=/path/to/tgfx.a` instead. The example uses the host tool alongside
the installed module. If you copy the example elsewhere, set `TGFX_HOST_TOOLS` to the
host installation prefix. To integrate it in a project that already defines `tgfx`,
use `add_subdirectory` on the example and link `GainEffect` to your application.
The filter has no window or application entry point.

### Check and inspect a program

From the example directory with the host tool on PATH, run

```sh
shader_program_tool Gain.vert Gain.frag --check
shader_program_tool Gain.vert Gain.frag --check --targets metal,vulkan --dump-dir build/preview
```

Use the same defines and targets as the application. `--check` skips C++ output,
ignores `--out-dir` and rejects `--depfile`. Explicit native compiler flags still
run the native compiler. Exit codes are 0 for success, 1 for a failed operation
and 2 for invalid arguments.

`--dump-dir` saves translated stages before native compilation. It works with
normal generation too. Look for files such as `Gain.frag.metal` and binary
`Gain.vert.spv`. Use a fresh directory after changing the shader. The tool
refuses to replace differing files. A translation failure produces no new dump.

### Generate sources manually

For a non-CMake build, add the package's `bin` directory to PATH and run the following
from a writable copy of the example.

```sh
shader_program_tool --version
shader_program_tool Gain.vert Gain.frag
```

| Files | Owner | Purpose |
| --- | --- | --- |
| `Gain.vert`, `Gain.frag` | Application | Full-screen geometry, texture sampling and gain |
| `GainEffect.h`, `GainEffect.cpp` | Application | Filter factory, pipeline state, buffers and render commands |
| `GainShader.h` | Tool | Uniform block types, resource slots and the Setup declaration |
| `GainShader.cpp` | Tool | Embedded shader payloads and selection of the active backend |

Compile both C++ sources with C++17, add the SDK include directory and link TGFX.
Given an existing TGFX canvas and a non-null image, draw the result with

```cpp
#include "GainEffect.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Image.h"

void Draw(tgfx::Canvas* canvas, const std::shared_ptr<tgfx::Image>& image) {
  auto filtered = image->makeWithFilter(example::MakeGainFilter(0.5f));
  if (filtered) {
    canvas->drawImage(filtered);
  }
}
```

`GainShader::Setup` creates the modules and supplies entry points and resource bindings.
Check its return value before creating the pipeline. Fill `GainShader::Params` and bind it at
`GainShader::Uniforms::Params`. The sampler uses `GainShader::Textures::sourceImage`.
The example uses output pixel centres and the filter offset to address the source texture.
It creates resources on each draw for clarity. For repeated draws, cache compatible pipelines
and immutable buffers per GPU and release them with the device.

## Add a shader to an existing CMake target

With CMake 3.13 or newer, include the module from the installed host package. Set
`TGFX_HOST_TOOLS` to its installation prefix. The target must already use C++17 and link TGFX.

```cmake
include("${TGFX_HOST_TOOLS}/share/shader_program_tool/cmake/TgfxShader.cmake")
tgfx_add_shader(MyApp VERTEX shaders/Gain.vert FRAGMENT shaders/Gain.frag)
```

Include `GainShader.h` from your C++ source. The build generates and compiles the pair under
the build directory, with private include paths for the consuming target. Use a unique
`NAME` per program when sharing a vertex shader. Paths are relative to the current source
directory. For example, to build a second program for two backends with a shared define, use

```cmake
tgfx_add_shader(MyApp NAME Mix VERTEX Common.vert FRAGMENT Mix.frag
                TARGETS metal vulkan DEFINES ENABLE_HDR=1)
```

Omit `TARGETS` for the CLI defaults. Pass native compiler flags through `OPTIONS`, for example
`TARGETS metal OPTIONS --metallib macosx --min-os 12.0`. To use a specific host executable,
configure with `-DTGFX_SHADER_PROGRAM_TOOL=/path/to/shader_program_tool`. Cross builds need
the executable for the machine running CMake.

## Choose outputs

The default package emits desktop GLSL, GLES (including WebGL), MSL, SPIR-V, HLSL and WGSL.
Drivers may still compile text and create pipelines at runtime. Restrict payloads with
`--targets` when the deployment backends are known. Setup fails for an omitted backend.
Web builds compile the same C++ sources with Emscripten.

```sh
shader_program_tool Gain.vert Gain.frag --targets gles,webgpu --out-dir generated/web
shader_program_tool Gain.vert Gain.frag --targets metal --metallib macosx --min-os 12.0 --out-dir generated/mac
shader_program_tool Gain.vert Gain.frag --targets d3d12 --dxbc --out-dir generated/win
```

Metal libraries require Xcode Metal tools and a matching SDK and minimum OS. DXBC requires
Windows and D3DCompiler. Use separate output directories for different platform builds.

## Share a vertex shader

Run the tool once per linked pair. Pass `--name` when the file stems differ.
For example, given a shared vertex stage and two compatible fragment stages, run

```sh
shader_program_tool Common.vert Blur.frag --name Blur
shader_program_tool Common.vert Mix.frag --name Mix
```

The tool evaluates preprocessor directives and `-D` definitions using each stage's declared
`#version` and profile before converting it to the common SPIR-V dialect. A stage without
`#version` uses GLSL 450. Output targets do not change source macros such as `GL_ES`.

Each pair has its own layout and Setup function. One RuntimeEffect can use both in successive
render passes. Write vertex positions with Y increasing downwards and clip depth in the range
`[0, w]`. The tool converts these coordinates for each backend. Set `primitive.frontFace` using
the visual winding in this Y-down space. For example, top left, top right, bottom left is
clockwise. Regenerate GL programs to apply this convention even with culling disabled.

Match varying names, types and interpolation qualifiers. Use named std140 uniform blocks and combined sampler2D uniforms.
A block shared by both stages must have the same layout, including member precision for GLES.
Matrices are column-major. Generated array and matrix fields include stride
padding. Use the generated types and slot constants for each program. The portable target
set supports fragment texture sampling only. Programs targeting `glsl` or `gles` cannot use
`gl_ClipDistance` because the GL pipeline does not enable individual clip planes.
Fragment shaders with `layout(early_fragment_tests) in;` cannot target `gles` (GLSL ES 300)
or `webgpu`. The desktop `glsl` output requires `GL_ARB_shader_image_load_store` for this mode.

## Upgrade the SDK

Keep shader sources, hand-written C++ and generation flags in version control. Treat each
generated header and source as a pair. Regenerate both when shaders, defines, target formats
or native compilation options change. When upgrading TGFX, use the tool from the same SDK
build, regenerate and recompile. The version in the banner identifies the TGFX release.
It does not guarantee binary compatibility between releases or identify a development commit.
For incremental builds, depend on both input files and the tool executable. Use `--depfile`
for Make or Ninja. Never edit generated files to retain custom drawing logic.

## Build the host package from source

After syncing the repository dependencies, run these commands from the repository root
using a native compiler. On Windows, use an x64 MSVC developer shell.

```sh
cmake -S tools/shader_program_tool -B build/program -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/program --target shader_program_tool
ctest --test-dir build/program --output-on-failure
cmake --install build/program --component shader_program_tool --prefix out/program
```
