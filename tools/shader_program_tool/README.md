# Custom filters with shader_program_tool

The tool translates one GLSL vertex and fragment pair into a C++ program for TGFX.
It runs on the build machine. Your application links the generated code and the TGFX SDK.
The example halves the RGB values of a premultiplied image and preserves its alpha.

## Migrate an existing RuntimeEffect

This change breaks binary compatibility. Two public types have changed layout.

- `ShaderModuleDescriptor` adds native shader payloads, uniform slots, sample mask
  output metadata and a format selector.
- `VertexBufferLayout` adds `shaderLocations` for explicit shader input locations.
  Leave it empty to keep the default mapping. To select locations explicitly,
  supply one location per attribute in the same order. For example, a layout
  with two attributes can set `layout.shaderLocations = {0, 2};`.

Rebuild applications and libraries that use either type, including those that pass
vertex buffer layouts through `RenderPipelineDescriptor`. Use matching TGFX headers
and library binaries. Regenerate shader bindings with the matching host tool.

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

Each pair has its own layout and Setup function. One RuntimeEffect can use both in successive
render passes. Write vertex positions with Y increasing downwards and clip depth in the range
`[0, w]`. The tool converts these coordinates for each backend. Match varying names, types and
interpolation qualifiers. Use named std140 uniform blocks and combined sampler2D uniforms.
A block shared by both stages must have the same layout, including member precision for GLES.
Matrices are column-major. Generated array and matrix fields include stride
padding. Use the generated types and slot constants for each program. The portable target
set supports fragment texture sampling only.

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
