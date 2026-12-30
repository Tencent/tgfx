/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
#include "ArrayVaryingEffect.h"
#include "FacingShader.h"
#include "InstancedGridRenderPass.h"
#include "MultisampleTestEffect.h"
#include "StencilMaskRenderPass.h"
#include "gpu/DrawingManager.h"
#include "gpu/GlobalCache.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ProgramInfo.h"
#include "gpu/ProxyProvider.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderCaps.h"
#include "gpu/TextureBindingValidation.h"
#include "gpu/UniformSlotShaderModule.h"
#include "gpu/VertexLayoutValidation.h"
#include "gpu/d3d12/D3D12RootSignatureKey.h"
#include "gpu/d3d12/D3D12ShaderBindings.h"
#include "gpu/d3d12/D3D12ShaderCacheKey.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/printers/StageNames.h"
#if defined(TGFX_USE_WEBGPU)
#include "gpu/webgpu/WGSLPrinter.h"
#include "gpu/webgpu/WebGPUUtil.h"
#elif defined(TGFX_USE_METAL)
#include "gpu/metal/MSLPrinter.h"
#elif defined(TGFX_USE_D3D12)
#include "gpu/hlsl/HLSLPrinter.h"
#elif !defined(TGFX_USE_VULKAN)
#include "gpu/glsl/GLSLPrinter.h"
#endif
#if defined(TGFX_USE_D3D12)
#include "gpu/d3d12/D3D12Util.h"
#endif
#include "gpu/processors/AtlasTextGeometryProcessor.h"
#include "gpu/processors/ClampedGradientEffect.h"
#include "gpu/processors/ComposeFragmentProcessor.h"
#include "gpu/processors/ConstColorProcessor.h"
#include "gpu/processors/DefaultGeometryProcessor.h"
#include "gpu/processors/LumaFragmentProcessor.h"
#include "gpu/processors/PerlinNoiseFragmentProcessor.h"
#include "gpu/processors/PorterDuffXferProcessor.h"
#include "gpu/processors/RRectEffect.h"
#include "gpu/processors/RectEffect.h"
#include "gpu/processors/SmoothRRectEffect.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/processors/TextureGrainNoiseFragmentProcessor.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/processors/XfermodeFragmentProcessor.h"
#include "gpu/proxies/DefaultTextureProxy.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/resources/DepthStencilTextureView.h"
#include "gpu/resources/TextureView.h"
#include "gpu/tasks/RuntimeDrawTask.h"
#include "layers/processors/GlassUDFTentBlurFragmentProcessor.h"
#include "tgfx/core/Bitmap.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Pixmap.h"
#include "tgfx/core/Shader.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/gpu/RenderPass.h"
#include "tgfx/gpu/Texture.h"
#include "utils/NativeShader.h"
#include "utils/TestUtils.h"

// Windows SDK headers define interface as a macro expanding to struct.
#ifdef interface
#undef interface
#endif

namespace tgfx {

namespace {

// Vertex shader: emits a full-screen quad and passes three constant scalar varyings to the
// fragment stage. The values are constants (not derived from vertex attributes) so rasterizer
// interpolation cannot perturb them — the fragment stage must see the exact same 1.0 / 0.5 /
// 0.25 triple across every pixel, isolating the varying-matching contract from any numerical
// noise.
static constexpr char VARYING_ORDER_VERTEX_SHADER[] = R"(
        in vec2 inPosition;

        out float vRed;
        out float vGreen;
        out float vBlue;

        void main() {
            gl_Position = vec4(inPosition, 0.0, 1.0);
            vRed = 1.0;
            vGreen = 0.5;
            vBlue = 0.25;
        }
    )";

// Fragment shader: deliberately declares the three `in` varyings in a DIFFERENT order from the
// vertex stage's `out` declarations (vertex: Red / Green / Blue; fragment: Blue / Red / Green).
// GL matches varyings by name, so the fragment reads back {1.0, 0.5, 0.25} and writes
// (255, 128, 64, 255). SPIR-V-based backends (Metal, Vulkan, D3D12) match by location — with
// ShaderCompiler's current per-stage `assignInputLocationQualifiers` /
// `assignOutputLocationQualifiers` policy each stage's locations are assigned in source order,
// so the fragment reads the wrong varying for each channel and produces a visibly different
// colour. This test pins the tgfx-level contract that a RuntimeEffect written in GLSL renders
// the same on every backend regardless of varying declaration order.
static constexpr char VARYING_ORDER_FRAGMENT_SHADER[] = R"(
        precision mediump float;

        in float vBlue;
        in float vRed;
        in float vGreen;

        out vec4 tgfx_FragColor;

        void main() {
            tgfx_FragColor = vec4(vRed, vGreen, vBlue, 1.0);
        }
    )";

// Native variants. For the GLSL path tgfx assigned varying locations by name, so a different
// declaration order still matched. The native formats declare the interface explicitly and are
// matched by location/semantic (SPIR-V, WGSL, HLSL) or by struct layout (Metal), so the sources
// below keep the "different order" shape where the backend supports it and pin the same colour.
static constexpr char ORDER_MSL_VERTEX_SHADER[] = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexIn {
  float2 inPosition [[attribute(0)]];
};

struct VertexOut {
  float4 position [[position]];
  float vRed;
  float vGreen;
  float vBlue;
};

vertex VertexOut main0(VertexIn in [[stage_in]]) {
  VertexOut out;
  out.position = float4(in.inPosition.x, -in.inPosition.y, 0.0, 1.0);
  out.vRed = 1.0;
  out.vGreen = 0.5;
  out.vBlue = 0.25;
  return out;
}
)";

static constexpr char ORDER_MSL_FRAGMENT_SHADER[] = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexOut {
  float4 position [[position]];
  float vRed;
  float vGreen;
  float vBlue;
};

fragment float4 main0(VertexOut in [[stage_in]]) {
  return float4(in.vRed, in.vGreen, in.vBlue, 1.0);
}
)";

static const uint32_t ORDER_VERTEX_SPIRV[] = {
    0x07230203, 0x00010300, 0x000d000b, 0x00000021, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x000a000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000d, 0x00000012, 0x0000001c,
    0x0000001d, 0x0000001f, 0x00030047, 0x0000000b, 0x00000002, 0x00050048, 0x0000000b, 0x00000000,
    0x0000000b, 0x00000000, 0x00050048, 0x0000000b, 0x00000001, 0x0000000b, 0x00000001, 0x00050048,
    0x0000000b, 0x00000002, 0x0000000b, 0x00000003, 0x00050048, 0x0000000b, 0x00000003, 0x0000000b,
    0x00000004, 0x00040047, 0x00000012, 0x0000001e, 0x00000000, 0x00040047, 0x0000001c, 0x0000001e,
    0x00000000, 0x00040047, 0x0000001d, 0x0000001e, 0x00000001, 0x00040047, 0x0000001f, 0x0000001e,
    0x00000002, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006,
    0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040015, 0x00000008, 0x00000020,
    0x00000000, 0x0004002b, 0x00000008, 0x00000009, 0x00000001, 0x0004001c, 0x0000000a, 0x00000006,
    0x00000009, 0x0006001e, 0x0000000b, 0x00000007, 0x00000006, 0x0000000a, 0x0000000a, 0x00040020,
    0x0000000c, 0x00000003, 0x0000000b, 0x0004003b, 0x0000000c, 0x0000000d, 0x00000003, 0x00040015,
    0x0000000e, 0x00000020, 0x00000001, 0x0004002b, 0x0000000e, 0x0000000f, 0x00000000, 0x00040017,
    0x00000010, 0x00000006, 0x00000002, 0x00040020, 0x00000011, 0x00000001, 0x00000010, 0x0004003b,
    0x00000011, 0x00000012, 0x00000001, 0x0004002b, 0x00000006, 0x00000014, 0x00000000, 0x0004002b,
    0x00000006, 0x00000015, 0x3f800000, 0x00040020, 0x00000019, 0x00000003, 0x00000007, 0x00040020,
    0x0000001b, 0x00000003, 0x00000006, 0x0004003b, 0x0000001b, 0x0000001c, 0x00000003, 0x0004003b,
    0x0000001b, 0x0000001d, 0x00000003, 0x0004002b, 0x00000006, 0x0000001e, 0x3f000000, 0x0004003b,
    0x0000001b, 0x0000001f, 0x00000003, 0x0004002b, 0x00000006, 0x00000020, 0x3e800000, 0x00050036,
    0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003d, 0x00000010,
    0x00000013, 0x00000012, 0x00050051, 0x00000006, 0x00000016, 0x00000013, 0x00000000, 0x00050051,
    0x00000006, 0x00000017, 0x00000013, 0x00000001, 0x00070050, 0x00000007, 0x00000018, 0x00000016,
    0x00000017, 0x00000014, 0x00000015, 0x00050041, 0x00000019, 0x0000001a, 0x0000000d, 0x0000000f,
    0x0003003e, 0x0000001a, 0x00000018, 0x0003003e, 0x0000001c, 0x00000015, 0x0003003e, 0x0000001d,
    0x0000001e, 0x0003003e, 0x0000001f, 0x00000020, 0x000100fd, 0x00010038,
};

static const uint32_t ORDER_FRAGMENT_SPIRV[] = {
    0x07230203, 0x00010300, 0x000d000b, 0x00000013, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0009000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x0000000b, 0x0000000d,
    0x0000000f, 0x00030010, 0x00000004, 0x00000007, 0x00040047, 0x00000009, 0x0000001e, 0x00000000,
    0x00040047, 0x0000000b, 0x0000001e, 0x00000000, 0x00040047, 0x0000000d, 0x0000001e, 0x00000001,
    0x00040047, 0x0000000f, 0x0000001e, 0x00000002, 0x00020013, 0x00000002, 0x00030021, 0x00000003,
    0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004,
    0x00040020, 0x00000008, 0x00000003, 0x00000007, 0x0004003b, 0x00000008, 0x00000009, 0x00000003,
    0x00040020, 0x0000000a, 0x00000001, 0x00000006, 0x0004003b, 0x0000000a, 0x0000000b, 0x00000001,
    0x0004003b, 0x0000000a, 0x0000000d, 0x00000001, 0x0004003b, 0x0000000a, 0x0000000f, 0x00000001,
    0x0004002b, 0x00000006, 0x00000011, 0x3f800000, 0x00050036, 0x00000002, 0x00000004, 0x00000000,
    0x00000003, 0x000200f8, 0x00000005, 0x0004003d, 0x00000006, 0x0000000c, 0x0000000b, 0x0004003d,
    0x00000006, 0x0000000e, 0x0000000d, 0x0004003d, 0x00000006, 0x00000010, 0x0000000f, 0x00070050,
    0x00000007, 0x00000012, 0x0000000c, 0x0000000e, 0x00000010, 0x00000011, 0x0003003e, 0x00000009,
    0x00000012, 0x000100fd, 0x00010038,
};

static constexpr char ORDER_WGSL_VERTEX_SHADER[] = R"(
struct VertexIn {
  @location(0) inPosition: vec2f,
};

struct VertexOut {
  @builtin(position) position: vec4f,
  @location(0) vRed: f32,
  @location(1) vGreen: f32,
  @location(2) vBlue: f32,
};

@vertex
fn main(in: VertexIn) -> VertexOut {
  var out: VertexOut;
  out.position = vec4f(in.inPosition, 0.0, 1.0);
  out.vRed = 1.0;
  out.vGreen = 0.5;
  out.vBlue = 0.25;
  return out;
}
)";

static constexpr char ORDER_WGSL_FRAGMENT_SHADER[] = R"(
struct VertexOut {
  @builtin(position) position: vec4f,
  @location(2) vBlue: f32,
  @location(0) vRed: f32,
  @location(1) vGreen: f32,
};

@fragment
fn main(in: VertexOut) -> @location(0) vec4f {
  return vec4f(in.vRed, in.vGreen, in.vBlue, 1.0);
}
)";

static constexpr char ORDER_HLSL_VERTEX_SHADER[] = R"(
struct VSIn {
  float2 inPosition : TEXCOORD0;
};

struct VSOut {
  float4 position : SV_Position;
  float vRed : TEXCOORD0;
  float vGreen : TEXCOORD1;
  float vBlue : TEXCOORD2;
};

VSOut main(VSIn input) {
  VSOut output;
  output.position = float4(input.inPosition.x, -input.inPosition.y, 0.0, 1.0);
  output.vRed = 1.0;
  output.vGreen = 0.5;
  output.vBlue = 0.25;
  return output;
}
)";

static constexpr char ORDER_HLSL_FRAGMENT_SHADER[] = R"(
// The HLSL form keeps the struct members in VS declaration order: D3D12 validates the PS input
// signature's semantic sequence against the VS output signature, so the shuffled-declaration form
// the GLSL/MSL variants use is not a legal program here. The contract under test is unaffected —
// HLSL pairs by semantic, so the fragment still reads whatever T0/T1/T2 carry, which is exactly
// the location-based matching the GLSL path's shuffled declaration exercises.
struct PSIn {
  float4 position : SV_Position;
  float vRed : TEXCOORD0;
  float vGreen : TEXCOORD1;
  float vBlue : TEXCOORD2;
};

float4 main(PSIn input) : SV_Target {
  return float4(input.vRed, input.vGreen, input.vBlue, 1.0);
}
)";

static const NativeShaderStage ORDER_VERTEX_SOURCE = {VARYING_ORDER_VERTEX_SHADER,
                                                      ORDER_MSL_VERTEX_SHADER,
                                                      ORDER_VERTEX_SPIRV,
                                                      sizeof(ORDER_VERTEX_SPIRV) / sizeof(uint32_t),
                                                      ORDER_WGSL_VERTEX_SHADER,
                                                      ORDER_HLSL_VERTEX_SHADER,
                                                      {}};

static const NativeShaderStage ORDER_FRAGMENT_SOURCE = {
    VARYING_ORDER_FRAGMENT_SHADER,
    ORDER_MSL_FRAGMENT_SHADER,
    ORDER_FRAGMENT_SPIRV,
    sizeof(ORDER_FRAGMENT_SPIRV) / sizeof(uint32_t),
    ORDER_WGSL_FRAGMENT_SHADER,
    ORDER_HLSL_FRAGMENT_SHADER,
    {}};

struct VaryingOrderVertex {
  float x;
  float y;
};

static std::shared_ptr<RenderPipeline> CreateVaryingOrderPipeline(
    GPU* gpu, const BindingLayout& layout = {}) {
  std::shared_ptr<ShaderModule> vertexShader = nullptr;
  std::shared_ptr<ShaderModule> fragmentShader = nullptr;
  if (!CreateNativeShaderModules(gpu, ORDER_VERTEX_SOURCE, ORDER_FRAGMENT_SOURCE, &vertexShader,
                                 &fragmentShader)) {
    return nullptr;
  }

  RenderPipelineDescriptor descriptor = {};
  Attribute position = {"inPosition", VertexFormat::Float2};
  VertexBufferLayout vertexLayout({position}, VertexStepMode::Vertex);
  descriptor.vertex.bufferLayouts = {vertexLayout};
  descriptor.vertex.module = vertexShader;
  descriptor.fragment.module = fragmentShader;

  PipelineColorAttachment colorAttachment = {};
  colorAttachment.blendEnable = false;
  descriptor.fragment.colorAttachments.push_back(colorAttachment);

  descriptor.layout = layout;
  return gpu->createRenderPipeline(descriptor);
}

// Vertex shader: draws a full-screen quad using a scale factor pulled from a vertex-only UBO. The
// UBO's payload beyond scale.xy is padding whose bytes are chosen so that if a location-mismatch
// bug on a SPIR-V based backend causes the fragment stage to accidentally read this buffer, the
// resulting pixel colour is obviously different from the intended green output — see the
// UNIFORM_BUFFER_BINDING_FRAGMENT_SHADER commentary below.
static constexpr char UNIFORM_BUFFER_BINDING_VERTEX_SHADER[] = R"(
        in vec2 inPosition;

        layout(std140) uniform VertexArgs {
            vec4 scaleAndFiller;
        };

        void main() {
            gl_Position = vec4(inPosition * scaleAndFiller.xy, 0.0, 1.0);
        }
    )";

// Fragment shader: writes a solid colour taken from a fragment-only UBO. Combined with the CPU
// side declaring `uniformBlocks = {{"VertexArgs", 0, Vertex}, {"FragmentArgs", 1, Fragment}}` and
// calls to `setUniformBuffer(0, vertBuf, ...)` / `setUniformBuffer(1, fragBuf, ...)`, this pins
// the tgfx-level contract that each declared UBO binding number identifies a specific buffer
// regardless of which stage(s) actually read it.
//
// GL matches uniform blocks by name at link time via `glUniformBlockBinding`, so it renders the
// intended solid colour. Before the binding resolution was unified across backends, SPIR-V based
// backends (Metal, Vulkan / D3D12 by symmetry) matched UBO binding numbers per-stage: ShaderCompiler
// numbered each stage's custom UBOs from 0 in source order, so on Metal the fragment stage's
// `FragmentArgs` ended up at Metal buffer index 0 while the CPU wrote the fragment buffer at index
// 1. The fragment shader then read the wrong slot and picked up whatever happened to sit at index 0
// (nothing / garbage / the vertex buffer), producing a non-green pixel. This test pins the corrected
// name-keyed resolution.
static constexpr char UNIFORM_BUFFER_BINDING_FRAGMENT_SHADER[] = R"(
        precision mediump float;

        layout(std140) uniform FragmentArgs {
            vec4 color;
        };

        out vec4 tgfx_FragColor;

        void main() {
            tgfx_FragColor = color;
        }
    )";

// Native variants: the block names must resolve through ShaderModuleDescriptor::uniformSlots on
// the non-GLSL paths. Each stage keeps its own dense physical slot (0), so the CPU-side logical
// bindings (0 and 1) can only reach the right buffer through the name-keyed resolution this test
// pins.
static constexpr char UBO_MSL_VERTEX_SHADER[] = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexIn {
  float2 inPosition [[attribute(0)]];
};

struct VertexArgs {
  float4 scaleAndFiller;
};

vertex float4 main0(VertexIn in [[stage_in]], constant VertexArgs& args [[buffer(0)]]) {
  float2 scaled = in.inPosition * args.scaleAndFiller.xy;
  return float4(scaled.x, -scaled.y, 0.0, 1.0);
}
)";

static constexpr char UBO_MSL_FRAGMENT_SHADER[] = R"(
#include <metal_stdlib>
using namespace metal;

struct FragmentArgs {
  float4 color;
};

fragment float4 main0(constant FragmentArgs& args [[buffer(0)]]) {
  return args.color;
}
)";

static const uint32_t UBO_VERTEX_SPIRV[] = {
    0x07230203, 0x00010300, 0x000d000b, 0x00000023, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0007000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000d, 0x00000012, 0x00030047,
    0x0000000b, 0x00000002, 0x00050048, 0x0000000b, 0x00000000, 0x0000000b, 0x00000000, 0x00050048,
    0x0000000b, 0x00000001, 0x0000000b, 0x00000001, 0x00050048, 0x0000000b, 0x00000002, 0x0000000b,
    0x00000003, 0x00050048, 0x0000000b, 0x00000003, 0x0000000b, 0x00000004, 0x00040047, 0x00000012,
    0x0000001e, 0x00000000, 0x00030047, 0x00000014, 0x00000002, 0x00050048, 0x00000014, 0x00000000,
    0x00000023, 0x00000000, 0x00040047, 0x00000016, 0x00000021, 0x00000000, 0x00040047, 0x00000016,
    0x00000022, 0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016,
    0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040015, 0x00000008,
    0x00000020, 0x00000000, 0x0004002b, 0x00000008, 0x00000009, 0x00000001, 0x0004001c, 0x0000000a,
    0x00000006, 0x00000009, 0x0006001e, 0x0000000b, 0x00000007, 0x00000006, 0x0000000a, 0x0000000a,
    0x00040020, 0x0000000c, 0x00000003, 0x0000000b, 0x0004003b, 0x0000000c, 0x0000000d, 0x00000003,
    0x00040015, 0x0000000e, 0x00000020, 0x00000001, 0x0004002b, 0x0000000e, 0x0000000f, 0x00000000,
    0x00040017, 0x00000010, 0x00000006, 0x00000002, 0x00040020, 0x00000011, 0x00000001, 0x00000010,
    0x0004003b, 0x00000011, 0x00000012, 0x00000001, 0x0003001e, 0x00000014, 0x00000007, 0x00040020,
    0x00000015, 0x00000002, 0x00000014, 0x0004003b, 0x00000015, 0x00000016, 0x00000002, 0x00040020,
    0x00000017, 0x00000002, 0x00000007, 0x0004002b, 0x00000006, 0x0000001c, 0x00000000, 0x0004002b,
    0x00000006, 0x0000001d, 0x3f800000, 0x00040020, 0x00000021, 0x00000003, 0x00000007, 0x00050036,
    0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003d, 0x00000010,
    0x00000013, 0x00000012, 0x00050041, 0x00000017, 0x00000018, 0x00000016, 0x0000000f, 0x0004003d,
    0x00000007, 0x00000019, 0x00000018, 0x0007004f, 0x00000010, 0x0000001a, 0x00000019, 0x00000019,
    0x00000000, 0x00000001, 0x00050085, 0x00000010, 0x0000001b, 0x00000013, 0x0000001a, 0x00050051,
    0x00000006, 0x0000001e, 0x0000001b, 0x00000000, 0x00050051, 0x00000006, 0x0000001f, 0x0000001b,
    0x00000001, 0x00070050, 0x00000007, 0x00000020, 0x0000001e, 0x0000001f, 0x0000001c, 0x0000001d,
    0x00050041, 0x00000021, 0x00000022, 0x0000000d, 0x0000000f, 0x0003003e, 0x00000022, 0x00000020,
    0x000100fd, 0x00010038,

};

static const uint32_t UBO_FRAGMENT_SPIRV[] = {
    0x07230203, 0x00010300, 0x000d000b, 0x00000012, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0006000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x00030010, 0x00000004,
    0x00000007, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00030047, 0x0000000a, 0x00000002,
    0x00050048, 0x0000000a, 0x00000000, 0x00000023, 0x00000000, 0x00040047, 0x0000000c, 0x00000021,
    0x00000000, 0x00040047, 0x0000000c, 0x00000022, 0x00000001, 0x00020013, 0x00000002, 0x00030021,
    0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006,
    0x00000004, 0x00040020, 0x00000008, 0x00000003, 0x00000007, 0x0004003b, 0x00000008, 0x00000009,
    0x00000003, 0x0003001e, 0x0000000a, 0x00000007, 0x00040020, 0x0000000b, 0x00000002, 0x0000000a,
    0x0004003b, 0x0000000b, 0x0000000c, 0x00000002, 0x00040015, 0x0000000d, 0x00000020, 0x00000001,
    0x0004002b, 0x0000000d, 0x0000000e, 0x00000000, 0x00040020, 0x0000000f, 0x00000002, 0x00000007,
    0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x00050041,
    0x0000000f, 0x00000010, 0x0000000c, 0x0000000e, 0x0004003d, 0x00000007, 0x00000011, 0x00000010,
    0x0003003e, 0x00000009, 0x00000011, 0x000100fd, 0x00010038,
};

static constexpr char UBO_WGSL_VERTEX_SHADER[] = R"(
struct VertexIn {
  @location(0) inPosition: vec2f,
};

struct VertexArgs {
  scaleAndFiller: vec4f,
};

@group(0) @binding(0) var<uniform> args: VertexArgs;

@vertex
fn main(in: VertexIn) -> @builtin(position) vec4f {
  return vec4f(in.inPosition * args.scaleAndFiller.xy, 0.0, 1.0);
}
)";

static constexpr char UBO_WGSL_FRAGMENT_SHADER[] = R"(
struct FragmentArgs {
  color: vec4f,
};

@group(1) @binding(0) var<uniform> args: FragmentArgs;

@fragment
fn main() -> @location(0) vec4f {
  return args.color;
}
)";

static constexpr char UBO_HLSL_VERTEX_SHADER[] = R"(
cbuffer VertexArgs : register(b0) {
  float4 scaleAndFiller;
};

struct VSIn {
  float2 inPosition : TEXCOORD0;
};

float4 main(VSIn input) : SV_Position {
  float2 scaled = input.inPosition * scaleAndFiller.xy;
  return float4(scaled.x, -scaled.y, 0.0, 1.0);
}
)";

static constexpr char UBO_HLSL_FRAGMENT_SHADER[] = R"(
cbuffer FragmentArgs : register(b0) {
  float4 color;
};

float4 main() : SV_Target {
  return color;
}
)";

static const NativeShaderStage UBO_VERTEX_SOURCE = {UNIFORM_BUFFER_BINDING_VERTEX_SHADER,
                                                    UBO_MSL_VERTEX_SHADER,
                                                    UBO_VERTEX_SPIRV,
                                                    sizeof(UBO_VERTEX_SPIRV) / sizeof(uint32_t),
                                                    UBO_WGSL_VERTEX_SHADER,
                                                    UBO_HLSL_VERTEX_SHADER,
                                                    {{"VertexArgs", 0}}};

static const NativeShaderStage UBO_FRAGMENT_SOURCE = {UNIFORM_BUFFER_BINDING_FRAGMENT_SHADER,
                                                      UBO_MSL_FRAGMENT_SHADER,
                                                      UBO_FRAGMENT_SPIRV,
                                                      sizeof(UBO_FRAGMENT_SPIRV) / sizeof(uint32_t),
                                                      UBO_WGSL_FRAGMENT_SHADER,
                                                      UBO_HLSL_FRAGMENT_SHADER,
                                                      {{"FragmentArgs", 0}}};

struct UniformBufferBindingVertex {
  float x;
  float y;
};

struct UniformBufferBindingVertexArgs {
  float scaleX;
  float scaleY;
  float fillerZ;
  float fillerW;
};

struct UniformBufferBindingFragmentArgs {
  float r;
  float g;
  float b;
  float a;
};

static bool CreateUniformBindingShaders(GPU* gpu, std::shared_ptr<ShaderModule>* vertexShader,
                                        std::shared_ptr<ShaderModule>* fragmentShader) {
  return CreateNativeShaderModules(gpu, UBO_VERTEX_SOURCE, UBO_FRAGMENT_SOURCE, vertexShader,
                                   fragmentShader);
}

static std::shared_ptr<RenderPipeline> CreateUniformBufferBindingPipeline(GPU* gpu,
                                                                          bool explicitLayout) {
  std::shared_ptr<ShaderModule> vertexShader = nullptr;
  std::shared_ptr<ShaderModule> fragmentShader = nullptr;
  if (!CreateUniformBindingShaders(gpu, &vertexShader, &fragmentShader)) {
    return nullptr;
  }

  RenderPipelineDescriptor descriptor = {};
  Attribute position = {"inPosition", VertexFormat::Float2};
  VertexBufferLayout vertexLayout({position}, VertexStepMode::Vertex);
  descriptor.vertex.bufferLayouts = {vertexLayout};
  descriptor.vertex.module = vertexShader;
  descriptor.fragment.module = fragmentShader;

  PipelineColorAttachment colorAttachment = {};
  colorAttachment.blendEnable = false;
  descriptor.fragment.colorAttachments.push_back(colorAttachment);

  // Two distinct binding numbers, each visible to exactly one stage. This is the exact shape
  // libpag's MotionBlurFilter uses and the reason the current tgfx UBO-binding contract leaks
  // per-stage numbering semantics onto callers on SPIR-V based backends.
  if (explicitLayout) {
    descriptor.layout.uniformBlocks = {{"VertexArgs", 0, ShaderVisibility::Vertex},
                                       {"FragmentArgs", 1, ShaderVisibility::Fragment}};
  }

  return gpu->createRenderPipeline(descriptor);
}

#if defined(TGFX_TEST_BACKEND_GL)
static constexpr char UNUSED_OUTPUT_VERTEX_SHADER[] = R"(
        in vec2 inPosition;

        out float vUsed;
        out float vUnused;

        void main() {
            gl_Position = vec4(inPosition, 0.0, 1.0);
            vUsed = 1.0;
            vUnused = 0.0;
        }
    )";

static constexpr char USED_INPUT_FRAGMENT_SHADER[] = R"(
        precision mediump float;

        in float vUsed;

        out vec4 tgfx_FragColor;

        void main() {
            tgfx_FragColor = vec4(vUsed, 0.0, 0.0, 1.0);
        }
    )";
#endif

}  // namespace

// ==================== GPU Tests ====================

#if defined(TGFX_USE_WEBGPU)
TGFX_TEST(GPURenderTest, WebGPURequiresExactVertexFormats) {
  EXPECT_EQ(ToWGPUVertexFormat(VertexFormat::Half), WGPUVertexFormat_Undefined);
  EXPECT_EQ(ToWGPUVertexFormat(VertexFormat::Half3), WGPUVertexFormat_Undefined);
  EXPECT_EQ(ToWGPUVertexFormat(VertexFormat::UByteNormalized), WGPUVertexFormat_Undefined);
  EXPECT_EQ(ToWGPUVertexFormat(VertexFormat::UByte3Normalized), WGPUVertexFormat_Undefined);
  EXPECT_EQ(ToWGPUVertexFormat(VertexFormat::Half2), WGPUVertexFormat_Float16x2);
}
#endif

#if defined(TGFX_USE_D3D12)
TGFX_TEST(GPURenderTest, D3D12RequiresExactVertexFormats) {
  EXPECT_EQ(ToD3D12VertexFormat(VertexFormat::Half3), DXGI_FORMAT_UNKNOWN);
  EXPECT_EQ(ToD3D12VertexFormat(VertexFormat::UByte3Normalized), DXGI_FORMAT_UNKNOWN);
  EXPECT_EQ(ToD3D12VertexFormat(VertexFormat::Half2), DXGI_FORMAT_R16G16_FLOAT);
}
#endif

namespace {
class TestUniformModule final : public UniformSlotShaderModule {
 public:
  explicit TestUniformModule(std::map<std::string, unsigned> slots)
      : UniformSlotShaderModule(std::move(slots)) {
  }
};
}  // namespace

TGFX_TEST(GPURenderTest, UniformSlotsRejectPhysicalAliases) {
  TestUniformModule module({{"First", 0}, {"Second", 0}});
  std::map<unsigned, UniformSlotMapping> slots;
  for (auto stage : {ShaderVisibility::Vertex, ShaderVisibility::Fragment}) {
    std::string error;
    auto vertex = stage == ShaderVisibility::Vertex ? &module : nullptr;
    auto fragment = stage == ShaderVisibility::Fragment ? &module : nullptr;
    EXPECT_FALSE(ResolveUniformSlots(vertex, fragment, {{"First", 1, stage}, {"Second", 2, stage}},
                                     slots, error));
    EXPECT_NE(error.find(stage == ShaderVisibility::Vertex ? "vertex" : "fragment"),
              std::string::npos);
    EXPECT_NE(error.find("slot 0"), std::string::npos);
  }
}

TGFX_TEST(GPURenderTest, UniformSlotsRequireEveryBlockEvenIfSlotsOverlap) {
  TestUniformModule module({{"First", 0}, {"Second", 0}});
  std::map<unsigned, UniformSlotMapping> slots;
  std::string error;
  EXPECT_FALSE(ResolveUniformSlots(&module, nullptr, {{"First", 1, ShaderVisibility::Vertex}},
                                   slots, error));
  EXPECT_NE(error.find("Second"), std::string::npos);
}

TGFX_TEST(GPURenderTest, UniformSlotsRejectRepeatedBlock) {
  TestUniformModule module({{"Tint", 3}});
  std::map<unsigned, UniformSlotMapping> slots;
  std::string error;
  EXPECT_FALSE(ResolveUniformSlots(
      &module, nullptr,
      {{"Tint", 1, ShaderVisibility::Vertex}, {"Tint", 2, ShaderVisibility::Vertex}}, slots,
      error));
  EXPECT_NE(error.find("slot 3"), std::string::npos);
}

TGFX_TEST(GPURenderTest, UniformSlotsAllowReuseAcrossStages) {
  TestUniformModule vertex({{"Transform", 0}});
  TestUniformModule fragment({{"Tint", 0}});
  std::map<unsigned, UniformSlotMapping> slots;
  std::string error;
  ASSERT_TRUE(ResolveUniformSlots(
      &vertex, &fragment,
      {{"Transform", 1, ShaderVisibility::Vertex}, {"Tint", 2, ShaderVisibility::Fragment}}, slots,
      error))
      << error;
  ASSERT_EQ(slots.size(), 2u);
  EXPECT_EQ(slots.at(1).vertexSlot, 0u);
  EXPECT_FALSE(slots.at(1).fragmentSlot);
  EXPECT_EQ(slots.at(2).fragmentSlot, 0u);
  EXPECT_FALSE(slots.at(2).vertexSlot);
}

TGFX_TEST(GPURenderTest, UniformSlotsRejectDuplicateLogicalBinding) {
  TestUniformModule module({{"First", 0}, {"Second", 1}});
  std::map<unsigned, UniformSlotMapping> slots;
  std::string error;
  EXPECT_FALSE(ResolveUniformSlots(
      &module, nullptr,
      {{"First", 1, ShaderVisibility::Vertex}, {"Second", 1, ShaderVisibility::Vertex}}, slots,
      error));
  EXPECT_NE(error.find("logical binding 1"), std::string::npos);
}

TEST(D3D12ShaderCacheKeyTest, IgnoresOnlyInactivePayloads) {
  std::unordered_set<D3D12ShaderCacheKey, D3D12ShaderCacheKeyHash> keys;
  ShaderModuleDescriptor descriptor = {};
  descriptor.format = ShaderCodeFormat::HLSL;
  descriptor.code = "source";
  descriptor.binaryData = {1, 0, 2};
  EXPECT_TRUE(keys.emplace(descriptor).second);
  descriptor.binaryData.back() = 3;
  EXPECT_FALSE(keys.emplace(descriptor).second);
  descriptor.code += "2";
  EXPECT_TRUE(keys.emplace(descriptor).second);
  descriptor.format = ShaderCodeFormat::DXBC;
  EXPECT_TRUE(keys.emplace(descriptor).second);
  descriptor.code.clear();
  EXPECT_FALSE(keys.emplace(descriptor).second);
  descriptor.binaryData.back() = 4;
  EXPECT_TRUE(keys.emplace(descriptor).second);
  descriptor.stage = ShaderStage::Fragment;
  EXPECT_TRUE(keys.emplace(descriptor).second);
  descriptor.uniformSlots["Params"] = 1;
  EXPECT_TRUE(keys.emplace(descriptor).second);
}

TEST(RootSignatureKeyTest, RejectsUnverifiedConstantBufferRegisters) {
  EXPECT_TRUE(ValidateD3D12UniformSlots({{"Params", 13}}));
  for (unsigned slot : {14u, 255u, 256u, UINT32_MAX}) {
    EXPECT_FALSE(ValidateD3D12UniformSlots({{"Params", slot}}));
  }
  EXPECT_FALSE(ValidateD3D12UniformSlots({{"Params", 256}}, {{"Other", 256}}));
  EXPECT_FALSE(ValidateD3D12UniformSlots({{"Params", 256}}, {{"Params", 255}}));
  EXPECT_TRUE(ValidateD3D12UniformSlots({{"Params", 256}}, {{"Params", 256}}));
}

TEST(RootSignatureKeyTest, DistinguishesFullWidthRegistersAndMissingStages) {
  const std::optional<uint32_t> slots[] = {std::nullopt, 0u, 255u, 256u, UINT32_MAX};
  std::set<std::vector<uint8_t>> keys;
  for (auto vertex : slots) {
    for (auto fragment : slots) {
      std::vector<uint8_t> key;
      RootSignatureKey::AppendRegister(key, vertex);
      RootSignatureKey::AppendRegister(key, fragment);
      EXPECT_TRUE(keys.insert(key).second);
    }
  }
}

TGFX_TEST(GPURenderTest, PipelineLayoutDeviceLimits) {
  VertexDescriptor vertex = {};
  VertexBufferLayout a({{"a", VertexFormat::Float2}, {"b", VertexFormat::Float2}});
  a.shaderLocations = {2, 5};
  vertex.bufferLayouts = {a};
  EXPECT_TRUE(ValidateVertexLayouts(vertex, 6));
  EXPECT_FALSE(ValidateVertexLayouts(vertex, 5));
  vertex.bufferLayouts[0].shaderLocations.clear();
  EXPECT_FALSE(ValidateVertexLayouts(vertex, 1));
  EXPECT_TRUE(ValidateVertexLayouts(vertex, 1, true));

  GPULimits limits = {};
  limits.maxSamplersPerShaderStage = 1;
  BindingLayout vertexOnly = {};
  vertexOnly.textureSamplers.emplace_back("v", 0, ShaderVisibility::Vertex);
  EXPECT_TRUE(ValidateTextureBindings(vertexOnly, limits));
  limits.maxVertexSamplers = 0;
  EXPECT_FALSE(ValidateTextureBindings(vertexOnly, limits));
  vertexOnly.textureSamplers[0].visibility = ShaderVisibility::VertexFragment;
  EXPECT_FALSE(ValidateTextureBindings(vertexOnly, limits));
  vertexOnly.textureSamplers[0].visibility = ShaderVisibility::Fragment;
  EXPECT_TRUE(ValidateTextureBindings(vertexOnly, limits));
  limits.maxVertexSamplers = 2;
  BindingLayout layout = {};
  layout.textureSamplers.emplace_back("a", 0, ShaderVisibility::VertexFragment);
  layout.textureSamplers.emplace_back("b", 1, ShaderVisibility::Vertex);
  EXPECT_TRUE(ValidateTextureBindings(layout, limits));
  layout.textureSamplers[1].visibility = ShaderVisibility::Fragment;
  EXPECT_FALSE(ValidateTextureBindings(layout, limits));
  layout.textureSamplers[1].visibility = ShaderVisibility::Vertex;
  layout.textureSamplers.emplace_back("c", 2, ShaderVisibility::Vertex);
  EXPECT_FALSE(ValidateTextureBindings(layout, limits));
}

TGFX_TEST(GPURenderTest, SamplerSlotsSpanBothShaderStages) {
  GPULimits limits = {};
  limits.maxSamplersPerShaderStage = 16;
  BindingLayout layout = {};
  for (unsigned i = 0; i < 15; ++i) {
    layout.textureSamplers.emplace_back("v" + std::to_string(i), 100 + i, ShaderVisibility::Vertex);
  }
  layout.textureSamplers.emplace_back("shared", 200, ShaderVisibility::VertexFragment);
  EXPECT_TRUE(ValidateTextureBindings(layout, limits, SamplerContract::D3D12Slots));
  layout.textureSamplers.emplace_back("last", 201, ShaderVisibility::Fragment);
  EXPECT_TRUE(ValidateTextureBindings(layout, limits));
  EXPECT_FALSE(ValidateTextureBindings(layout, limits, SamplerContract::D3D12Slots));
  layout.textureSamplers.front().visibility = ShaderVisibility::Fragment;
  layout.textureSamplers.back().visibility = ShaderVisibility::Vertex;
  EXPECT_FALSE(ValidateTextureBindings(layout, limits, SamplerContract::D3D12Slots));
}

TGFX_TEST(GPURenderTest, VertexLayoutChecksAttributeByteRanges) {
  VertexDescriptor vertex = {};
  vertex.bufferLayouts = {
      VertexBufferLayout({{"a", VertexFormat::Half3}, {"b", VertexFormat::Half}})};
  EXPECT_TRUE(ValidateVertexLayouts(vertex));
  vertex.bufferLayouts[0].stride = 7;
  EXPECT_FALSE(ValidateVertexLayouts(vertex));
  vertex.bufferLayouts[0].stride = 12;
  EXPECT_TRUE(ValidateVertexLayouts(vertex));
}

TEST(VertexLayoutTest, ExplicitLocationsAndSkippedInputsStillConsumeOrdinals) {
  VertexDescriptor vertex = {};
  VertexBufferLayout first({{"a", VertexFormat::Float2}});
  first.shaderLocations = {7};
  VertexBufferLayout second({{"unused", VertexFormat::Float3}, {"c", VertexFormat::Float2}});
  vertex.bufferLayouts = {first, {}, second};
  ASSERT_TRUE(ValidateVertexLayouts(vertex, 8));
  VertexAttributeCursor cursor(vertex);
  auto a = cursor.next();
  ASSERT_TRUE(a);
  EXPECT_EQ(a->location, 7u);
  EXPECT_EQ(a->bufferIndex, 0u);
  auto unused = cursor.next();
  ASSERT_TRUE(unused);
  EXPECT_EQ(unused->location, 1u);
  EXPECT_EQ(unused->offset, 0u);
  auto c = cursor.next();
  ASSERT_TRUE(c);
  EXPECT_EQ(c->location, 2u);
  EXPECT_EQ(c->bufferIndex, 2u);
  EXPECT_EQ(c->offset, 12u);
  EXPECT_EQ(c->attribute.name(), "c");
  EXPECT_FALSE(cursor.next());
}

TGFX_TEST(GPURenderTest, EffectiveVertexLocationsMustBeUnique) {
  VertexDescriptor vertex = {};
  VertexBufferLayout a({{"a", VertexFormat::Float2}});
  a.shaderLocations = {1};
  VertexBufferLayout b({{"b", VertexFormat::Float2}});
  vertex.bufferLayouts = {a, b};
  EXPECT_FALSE(ValidateVertexLayouts(vertex));
  vertex.bufferLayouts[1].shaderLocations = {1};
  EXPECT_FALSE(ValidateVertexLayouts(vertex));
  vertex.bufferLayouts[1].shaderLocations = {5};
  EXPECT_TRUE(ValidateVertexLayouts(vertex));
}

TGFX_TEST(GPURenderTest, DepthRenderPassTest) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/test_timestretch.png");
  ASSERT_TRUE(image != nullptr);
  TextureDescriptor depthTextureDesc(110, 110, PixelFormat::DEPTH24_STENCIL8, false, 1,
                                     TextureUsage::RENDER_ATTACHMENT);
  auto depthTexture = context->gpu()->createTexture(depthTextureDesc);
  ASSERT_TRUE(depthTexture != nullptr);
  TextureDescriptor renderTextureDesc(
      110, 110, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto renderTexture = context->gpu()->createTexture(renderTextureDesc);
  ASSERT_TRUE(renderTexture != nullptr);
  RenderPassDescriptor renderPassDescriptor(renderTexture);
  renderPassDescriptor.depthStencilAttachment.texture = depthTexture;
  auto commandEncoder = context->gpu()->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  auto renderPass = commandEncoder->beginRenderPass(renderPassDescriptor);
  ASSERT_TRUE(renderPass != nullptr);
}

TGFX_TEST(GPURenderTest, InstancedGridRender) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = context->gpu();

  // Create render texture
  constexpr uint32_t rows = 100;
  constexpr uint32_t columns = 100;
  const int width =
      static_cast<int>(InstancedGridRenderPass::GRID_SIZE * static_cast<float>(columns) +
                       InstancedGridRenderPass::GRID_SPACING * static_cast<float>(columns - 1));
  const int height =
      static_cast<int>(InstancedGridRenderPass::GRID_SIZE * static_cast<float>(rows) +
                       InstancedGridRenderPass::GRID_SPACING * static_cast<float>(rows - 1));

  TextureDescriptor renderTextureDesc(
      width, height, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto renderTexture = gpu->createTexture(renderTextureDesc);
  ASSERT_TRUE(renderTexture != nullptr);

  // Create render pass
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  auto renderPass = InstancedGridRenderPass::Make(rows, columns);
  ASSERT_TRUE(renderPass->onDraw(commandEncoder.get(), renderTexture));

  // Submit and wait for completion
  auto commandBuffer = commandEncoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface =
      Surface::MakeFrom(context, renderTexture->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);

  // Also compare with baseline
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/InstancedGridRender"));
}

// ==================== Stencil Pipeline Tests ====================

// End-to-end exercise of the stencil-aware pipeline plumbing introduced for the bezier
// rasterization render path: ProgramInfo's stencil/colourWriteMask cache key contributions,
// ProgramInfo forwarding `depthStencil` to the pipeline descriptor, and the GL
// stencil-state factory's no-op detection (which previously dropped any pipeline whose
// compare function was Always — exactly the configuration the mask pass uses).
//
// Pass 1 stamps a centred disc into the stencil buffer with compare=Always +
// passOp=Replace; pass 2 fills the entire viewport with red but is gated on stencil==1.
// Reading back the rendered pixels lets us verify both that the mask was written (centre
// pixel is red) and that the stencil test is precise (corner pixel is the clear colour).
TGFX_TEST(GPURenderTest, StencilMaskRenderPass) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  constexpr int SIZE = 200;
  TextureDescriptor renderTextureDesc(
      SIZE, SIZE, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto renderTexture = gpu->createTexture(renderTextureDesc);
  ASSERT_TRUE(renderTexture != nullptr);

  TextureDescriptor stencilTextureDesc(SIZE, SIZE, PixelFormat::DEPTH24_STENCIL8, false, 1,
                                       TextureUsage::RENDER_ATTACHMENT);
  auto stencilTexture = gpu->createTexture(stencilTextureDesc);
  ASSERT_TRUE(stencilTexture != nullptr);

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  // Cover colour: opaque red, in premultiplied space.
  auto coverColor = Color{1.0f, 0.0f, 0.0f, 1.0f}.premultiply();
  auto pass = StencilMaskRenderPass::Make(coverColor);
  ASSERT_TRUE(pass != nullptr);
  ASSERT_TRUE(pass->draw(encoder.get(), renderTexture, stencilTexture));

  auto commandBuffer = encoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  // Sample two pixels: the surface centre (well inside the disc, must be red) and a corner
  // (well outside the disc, must be the clear colour transparent black). The disc has
  // radius 0.6 in NDC, so a pixel 4 pixels in from the corner sits at NDC ~(-0.96, -0.96)
  // — comfortably outside.
  auto surface =
      Surface::MakeFrom(context, renderTexture->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  uint32_t centrePixel = 0;
  ASSERT_TRUE(surface->readPixels(info, &centrePixel, SIZE / 2, SIZE / 2));
  uint32_t cornerPixel = 0xDEADBEEF;
  ASSERT_TRUE(surface->readPixels(info, &cornerPixel, 4, 4));

  // RGBA_8888 byte order is R, G, B, A. The centre must read as opaque red; the corner must
  // read as the transparent-black clear colour.
  EXPECT_EQ(centrePixel, 0xFF0000FFu) << "centre pixel was not the opaque red cover colour";
  EXPECT_EQ(cornerPixel, 0u) << "corner pixel was not the clear colour";
}

TGFX_TEST(GPURenderTest, RenderTargetProxyGetStencil) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  std::shared_ptr<DepthStencilTextureView> shared = nullptr;
  {
    // Case 1: the attachment is lazily created on the first getStencil() call and reused
    // within the proxy on subsequent calls.
    auto proxy = RenderTargetProxy::Make(context, 96, 64, /*alphaOnly=*/false);
    ASSERT_TRUE(proxy != nullptr);
    shared = proxy->getStencil(1);
    ASSERT_TRUE(shared != nullptr);
    EXPECT_EQ(shared->width(), 96);
    EXPECT_EQ(shared->height(), 64);
    EXPECT_EQ(shared->sampleCount(), 1);
    auto second = proxy->getStencil(1);
    ASSERT_TRUE(second != nullptr);
    // Lazy-init contract: subsequent calls return the cached instance, not a fresh attachment.
    EXPECT_EQ(shared.get(), second.get());
  }

  {
    // Case 2: a proxy with the same spec reuses the cached attachment while it is still in
    // the nonpurgeable list.
    auto proxy = RenderTargetProxy::Make(context, 96, 64, /*alphaOnly=*/false);
    ASSERT_TRUE(proxy != nullptr);
    auto stencil = proxy->getStencil(1);
    ASSERT_TRUE(stencil != nullptr);
    EXPECT_EQ(stencil.get(), shared.get());
  }

  // Release the last strong reference so the attachment enters the purgeable queue.
  auto* released = shared.get();
  shared = nullptr;
  {
    // Case 3: a proxy with the same spec reactivates the same attachment from the purgeable
    // queue.
    auto proxy = RenderTargetProxy::Make(context, 96, 64, /*alphaOnly=*/false);
    ASSERT_TRUE(proxy != nullptr);
    auto stencil = proxy->getStencil(1);
    ASSERT_TRUE(stencil != nullptr);
    EXPECT_EQ(stencil.get(), released);
    shared = stencil;
  }

  {
    // Case 4: a proxy with a different spec gets a separate attachment.
    auto proxy = RenderTargetProxy::Make(context, 128, 64, /*alphaOnly=*/false);
    ASSERT_TRUE(proxy != nullptr);
    auto stencil = proxy->getStencil(1);
    ASSERT_TRUE(stencil != nullptr);
    EXPECT_NE(stencil.get(), shared.get());
  }
}

TGFX_TEST(GPURenderTest, MipmappedApproxTargetClearsPadding) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  constexpr int logicalSize = 17;
  constexpr int backingSize = 32;
  auto target = RenderTargetProxy::Make(context, logicalSize, logicalSize, false, 1, true,
                                        ImageOrigin::TopLeft, BackingFit::Approx);
  ASSERT_TRUE(target != nullptr);
  auto texture = target->asTextureProxy();
  ASSERT_TRUE(texture != nullptr);
  ASSERT_TRUE(texture->hasMipmaps());
  ASSERT_EQ(texture->backingStoreWidth(), backingSize);
  ASSERT_EQ(texture->backingStoreHeight(), backingSize);
  auto manager = context->drawingManager();
  manager->addOpsRenderTask(target, {}, PMColor::Red());
  auto blue =
      ConstColorProcessor::Make(context->drawingAllocator(), PMColor::Blue(), InputMode::Ignore);
  ASSERT_TRUE(manager->fillRTWithFP(target, std::move(blue), 0));
  ASSERT_TRUE(context->flushAndSubmit(true));
  auto backing = target->getRenderTarget();
  ASSERT_TRUE(backing != nullptr);
  auto surface =
      Surface::MakeFrom(context, backing->getBackendRenderTarget(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  ASSERT_EQ(surface->width(), backingSize);
  ASSERT_EQ(surface->height(), backingSize);
  Bitmap bitmap(backingSize, backingSize, false, false);
  {
    Pixmap pixels(bitmap);
    ASSERT_TRUE(surface->readPixels(pixels.info(), pixels.writablePixels()));
  }
  for (int y = 0; y < backingSize; y++) {
    for (int x = 0; x < backingSize; x++) {
      auto expected = x < logicalSize && y < logicalSize ? Color::Blue() : Color::Transparent();
      ASSERT_EQ(bitmap.getColor(x, y), expected) << "pixel " << x << ", " << y;
    }
  }

  auto reduced = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_TRUE(reduced != nullptr);
  SamplingArgs sampling = {};
  sampling.sampling = SamplingOptions(FilterMode::Nearest, MipmapMode::Nearest);
  auto matrix = Matrix::MakeScale(static_cast<float>(backingSize));
  auto backingView = backing->asTextureView();
  ASSERT_TRUE(backingView != nullptr);
  auto key = UniqueKey::Make();
  backingView->assignUniqueKey(key);
  auto fullTexture = context->proxyProvider()->findOrWrapTextureProxy(key);
  ASSERT_TRUE(fullTexture != nullptr);
  ASSERT_TRUE(fullTexture->hasMipmaps());
  ASSERT_EQ(fullTexture->width(), backingSize);
  ASSERT_EQ(fullTexture->height(), backingSize);
  auto processor = TextureEffect::Make(context->drawingAllocator(), fullTexture, sampling, &matrix);
  ASSERT_TRUE(manager->fillRTWithFP(reduced, std::move(processor), 0));
  ASSERT_TRUE(context->flushAndSubmit(true));
  auto reducedBacking = reduced->getRenderTarget();
  ASSERT_TRUE(reducedBacking != nullptr);
  auto reducedSurface =
      Surface::MakeFrom(context, reducedBacking->getBackendRenderTarget(), ImageOrigin::TopLeft);
  ASSERT_TRUE(reducedSurface != nullptr);
  auto color = reducedSurface->getColor(0, 0);
  EXPECT_EQ(color.red, 0.0f);
  EXPECT_EQ(color.green, 0.0f);
  EXPECT_NEAR(color.blue, color.alpha, 1.0f / 255.0f);
  EXPECT_GT(color.alpha, 0.2f);
  EXPECT_LT(color.alpha, 0.4f);
}

TGFX_TEST(GPURenderTest, NonMipmappedApproxTargetPreservesPadding) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto target = RenderTargetProxy::Make(context, 17, 17, false, 1, false, ImageOrigin::TopLeft,
                                        BackingFit::Approx);
  ASSERT_TRUE(target != nullptr);
  auto manager = context->drawingManager();
  manager->addOpsRenderTask(target, {}, PMColor::Red());
  auto blue =
      ConstColorProcessor::Make(context->drawingAllocator(), PMColor::Blue(), InputMode::Ignore);
  ASSERT_TRUE(manager->fillRTWithFP(target, std::move(blue), 0));
  ASSERT_TRUE(context->flushAndSubmit(true));
  auto backing = target->getRenderTarget();
  ASSERT_TRUE(backing != nullptr);
  auto surface =
      Surface::MakeFrom(context, backing->getBackendRenderTarget(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  EXPECT_EQ(surface->getColor(0, 0), PMColor::Blue());
  EXPECT_EQ(surface->getColor(31, 31), PMColor::Red());
}

// Verifies the setter/getter pair for ProgramInfo's stencil and colour-write-mask state, and
// that the colour write mask is propagated into the PipelineColorAttachment that
// ProgramInfo forwards to the backend. Without this, draw ops that need stencil-only
// passes (e.g. the bezier-rasterization stencil pass) could call setColorWriteMask(0) yet
// still emit colour writes downstream.
TGFX_TEST(GPURenderTest, ProgramInfoStencilAccessors) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto proxy = RenderTargetProxy::Make(context, 1, 1, /*alphaOnly=*/false);
  ASSERT_TRUE(proxy != nullptr);
  auto renderTarget = proxy->getRenderTarget();
  ASSERT_TRUE(renderTarget != nullptr);
  ProgramInfo info(renderTarget.get(), /*geometryProcessor=*/nullptr, /*fragmentProcessors=*/{},
                   /*numColorProcessors=*/0, /*xferProcessor=*/nullptr, BlendMode::SrcOver);

  // Defaults: no-op stencil, all colour channels writable.
  EXPECT_EQ(info.getColorWriteMask(), ColorWriteMask::All);
  EXPECT_EQ(info.getDepthStencil().format, PixelFormat::Unknown);
  EXPECT_EQ(info.getPipelineColorAttachment().colorWriteMask, ColorWriteMask::All);

  info.setColorWriteMask(0);
  DepthStencilDescriptor stencilDS = {};
  stencilDS.format = PixelFormat::DEPTH24_STENCIL8;
  stencilDS.stencilFront.compare = CompareFunction::Equal;
  stencilDS.stencilFront.passOp = StencilOperation::Replace;
  stencilDS.stencilBack = stencilDS.stencilFront;
  info.setDepthStencil(stencilDS);

  EXPECT_EQ(info.getColorWriteMask(), 0u);
  EXPECT_EQ(info.getDepthStencil().format, PixelFormat::DEPTH24_STENCIL8);
  EXPECT_EQ(info.getDepthStencil().stencilFront.compare, CompareFunction::Equal);
  EXPECT_EQ(info.getDepthStencil().stencilFront.passOp, StencilOperation::Replace);
  // The colour write mask must reach the PipelineColorAttachment that the program builder
  // forwards to the backend.
  EXPECT_EQ(info.getPipelineColorAttachment().colorWriteMask, 0u);
}

TGFX_TEST(GPURenderTest, FailedDestinationCopyPreventsProgramCreation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto proxy = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_NE(proxy, nullptr);
  auto target = proxy->getRenderTarget();
  ASSERT_NE(target, nullptr);
  auto allocator = context->drawingAllocator();
  auto gp = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});

  // The copy task could not allocate its destination. Even a successful retry during the
  // draw would yield an empty texture, since the copy task has already returned.
  class FailedCopy : public DefaultTextureProxy {
   public:
    FailedCopy() : DefaultTextureProxy(1, 1, PixelFormat::RGBA_8888) {
    }

    std::shared_ptr<TextureView> onMakeTexture(Context*) const override {
      ++attempts;
      return nullptr;
    }

    mutable int attempts = 0;
  };
  auto copy = std::make_shared<FailedCopy>();
  ASSERT_EQ(copy->getTextureView(), nullptr);
  auto xfer = PorterDuffXferProcessor::Make(allocator, BlendMode::Multiply, {copy, {}});
  ProgramInfo info(target.get(), gp.get(), {}, 0, xfer.get(), BlendMode::Multiply);
  EXPECT_EQ(info.getProgram(), nullptr);
  EXPECT_EQ(copy->attempts, 1);
}

// Verifies that ProgramInfo::getProgram()'s cache key distinguishes pipelines that share
// shaders but differ in colour write mask or stencil configuration. Otherwise the bezier
// rasterization stencil/cover passes would silently collapse onto a single cached program.
// This pins down the program-cache key encoding added for the stencil plumbing so any future
// regression there surfaces here, not at the much harder-to-diagnose draw call site.
TGFX_TEST(GPURenderTest, ProgramInfoStencilCacheKey) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto proxy = RenderTargetProxy::Make(context, 1, 1, /*alphaOnly=*/false);
  ASSERT_TRUE(proxy != nullptr);
  auto renderTarget = proxy->getRenderTarget();
  ASSERT_TRUE(renderTarget != nullptr);
  auto* allocator = context->drawingAllocator();

  // Each variant builds its own GeometryProcessor with the same parameters; the GP's key
  // contribution is content-addressed, so the three GPs hash identically and only the stencil
  // and colour-write-mask overlay should differentiate the cache lookups below.
  auto gpA = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
  auto gpA2 = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
  auto gpB = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
  auto gpC = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
  ASSERT_TRUE(gpA && gpA2 && gpB && gpC);

  DepthStencilDescriptor stencilDS = {};
  stencilDS.format = PixelFormat::DEPTH24_STENCIL8;
  stencilDS.stencilFront.compare = CompareFunction::Equal;
  stencilDS.stencilFront.passOp = StencilOperation::Replace;
  stencilDS.stencilBack = stencilDS.stencilFront;

  // Variant A: defaults.
  ProgramInfo infoA(renderTarget.get(), gpA.get(), {}, 0, nullptr, BlendMode::SrcOver);
  auto programA = infoA.getProgram();
  ASSERT_TRUE(programA != nullptr);

  // Variant A again: equivalent inputs must hit the same cached program.
  ProgramInfo infoA2(renderTarget.get(), gpA2.get(), {}, 0, nullptr, BlendMode::SrcOver);
  auto programA2 = infoA2.getProgram();
  EXPECT_EQ(programA2.get(), programA.get())
      << "identical ProgramInfo inputs should reuse the cached Program";

  // Variant B: differ only in colour write mask.
  ProgramInfo infoB(renderTarget.get(), gpB.get(), {}, 0, nullptr, BlendMode::SrcOver);
  infoB.setColorWriteMask(0);
  auto programB = infoB.getProgram();
  ASSERT_TRUE(programB != nullptr);
  EXPECT_NE(programB.get(), programA.get())
      << "differing colorWriteMask must not collapse onto the same cached Program";

  // Variant C: differ only in stencil configuration.
  ProgramInfo infoC(renderTarget.get(), gpC.get(), {}, 0, nullptr, BlendMode::SrcOver);
  infoC.setDepthStencil(stencilDS);
  auto programC = infoC.getProgram();
  ASSERT_TRUE(programC != nullptr);
  EXPECT_NE(programC.get(), programA.get())
      << "differing depthStencil must not collapse onto the same cached Program";
  EXPECT_NE(programC.get(), programB.get())
      << "differing depthStencil must not collapse with a colorWriteMask-only variant";
}

// ==================== Multisample Tests ====================

TGFX_TEST(GPURenderTest, MultisampleCount) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);

  // sampleCount=1: no MSAA, the diagonal edge should have hard aliased pixels.
  MultisampleConfig config1x = {};
  config1x.sampleCount = 1;
  config1x.outputColor = Color::Red();
  auto effect1x = MultisampleTestEffect::Make(config1x);
  auto filter1x = ImageFilter::Runtime(std::move(effect1x));
  auto image1x = image->makeWithFilter(std::move(filter1x));
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->drawImage(std::move(image1x));
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/MultisampleCount_1x"));

  // sampleCount=4: MSAA enabled, the diagonal edge should have smooth anti-aliased pixels.
  MultisampleConfig config4x = {};
  config4x.sampleCount = 4;
  config4x.outputColor = Color::Red();
  auto effect4x = MultisampleTestEffect::Make(config4x);
  auto filter4x = ImageFilter::Runtime(std::move(effect4x));
  auto image4x = image->makeWithFilter(std::move(filter4x));
  canvas->clear();
  canvas->drawImage(std::move(image4x));
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/MultisampleCount_4x"));
}

TGFX_TEST(GPURenderTest, MultisampleMask) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);

  // mask=0xFFFFFFFF: all samples enabled, should render the red triangle normally.
  MultisampleConfig configAllSamples = {};
  configAllSamples.sampleCount = 4;
  configAllSamples.sampleMask = 0xFFFFFFFF;
  configAllSamples.outputColor = Color::Red();
  auto effectAll = MultisampleTestEffect::Make(configAllSamples);
  auto filterAll = ImageFilter::Runtime(std::move(effectAll));
  auto imageAll = image->makeWithFilter(std::move(filterAll));
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->drawImage(std::move(imageAll));
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/MultisampleMask_AllSamples"));

  // mask=0x0: no samples written, the result should be the clear color (transparent).
  MultisampleConfig configNoSamples = {};
  configNoSamples.sampleCount = 4;
  configNoSamples.sampleMask = 0x0;
  configNoSamples.outputColor = Color::Red();
  auto effectNone = MultisampleTestEffect::Make(configNoSamples);
  auto filterNone = ImageFilter::Runtime(std::move(effectNone));
  auto imageNone = image->makeWithFilter(std::move(filterNone));
  canvas->clear();
  canvas->drawImage(std::move(imageNone));
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/MultisampleMask_NoSamples"));
}

TGFX_TEST(GPURenderTest, AlphaToCoverage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);

  // alphaToCoverage=false with alpha=0.5: all 4 samples get (0.5,0,0,0.5), resolve = (0.5,0,0,0.5)
  MultisampleConfig configOff = {};
  configOff.sampleCount = 4;
  configOff.outputColor = {1.0f, 0.0f, 0.0f, 0.5f};
  configOff.alphaToCoverage = false;
  auto effectOff = MultisampleTestEffect::Make(configOff);
  auto filterOff = ImageFilter::Runtime(std::move(effectOff));
  auto imageOff = image->makeWithFilter(std::move(filterOff));
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->drawImage(std::move(imageOff));
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/AlphaToCoverage_Off"));

  // alphaToCoverage=true with alpha=0.5: alpha drives coverage, ~2 of 4 samples written,
  // resolve produces a different (typically dimmer) result than alphaToCoverage=false.
  MultisampleConfig configOn = {};
  configOn.sampleCount = 4;
  configOn.outputColor = {1.0f, 0.0f, 0.0f, 0.5f};
  configOn.alphaToCoverage = true;
  auto effectOn = MultisampleTestEffect::Make(configOn);
  auto filterOn = ImageFilter::Runtime(std::move(effectOn));
  auto imageOn = image->makeWithFilter(std::move(filterOn));
  canvas->clear();
  canvas->drawImage(std::move(imageOn));
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/AlphaToCoverage_On"));
}

TGFX_TEST(GPURenderTest, ArrayVarying) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  // Use a 200x200 synthetic input so the filtered image is also 200x200. The effect draws an NDC
  // [-0.5, 0.5] quad, which lands a 100x100 rectangle centred in the 200x200 surface with a
  // 50-pixel margin on every side. The input pixel values are irrelevant — the effect ignores
  // its source texture and overwrites the entire filtered image with the blue quad.
  Bitmap inputBitmap(200, 200, false);
  auto image = Image::MakeFrom(std::move(inputBitmap));
  ASSERT_TRUE(image != nullptr);

  auto effect = ArrayVaryingEffect::Make();
  auto filter = ImageFilter::Runtime(std::move(effect));
  auto filtered = image->makeWithFilter(std::move(filter));
  auto surface = Surface::Make(context, 200, 200);
  auto canvas = surface->getCanvas();
  canvas->drawImage(std::move(filtered));
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/ArrayVarying"));
}

// Reproduces a cross-backend rendering divergence caused by declaring vertex `out` and
// fragment `in` varyings in different orders. GL links varyings by name and renders the
// intended colour; SPIR-V-based backends (Metal via GLSL → SPIR-V → MSL, Vulkan, D3D12) link
// by location, and tgfx's ShaderCompiler currently assigns locations per-stage in source
// order — so the mismatched order silently swaps channels on those backends.
//
// The vertex shader emits three constant scalar varyings (vRed=1.0, vGreen=0.5, vBlue=0.25)
// and the fragment shader declares them in a shuffled order (vBlue / vRed / vGreen) before
// writing vec4(vRed, vGreen, vBlue, 1.0). The centred quad means every rendered pixel carries the
// same colour, so the baseline captures a flat swatch surrounded by transparency and any
// location-order bug shows up as the swapped colour (Metal today renders vec4(vBlue, vRed,
// vGreen, 1.0)).
TGFX_TEST(GPURenderTest, VaryingOrderMismatch) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  constexpr int SIZE = 200;
  TextureDescriptor renderTextureDesc(
      SIZE, SIZE, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto renderTexture = gpu->createTexture(renderTextureDesc);
  ASSERT_TRUE(renderTexture != nullptr);

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);

  auto pipeline = CreateVaryingOrderPipeline(gpu);
  ASSERT_TRUE(pipeline != nullptr);

  RenderPassDescriptor renderPassDesc(renderTexture, LoadAction::Clear, StoreAction::Store,
                                      PMColor::Transparent());
  auto renderPass = encoder->beginRenderPass(renderPassDesc);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setPipeline(std::move(pipeline));

  // A centred quad covering the middle half of NDC in both axes. On the 200x200 surface this
  // yields a 100x100 rectangle with a 50-pixel margin on every side.
  VaryingOrderVertex quadVertices[] = {
      {-0.5f, -0.5f},
      {0.5f, -0.5f},
      {-0.5f, 0.5f},
      {0.5f, 0.5f},
  };
  auto vertexBuffer = gpu->createBuffer(sizeof(quadVertices), GPUBufferUsage::VERTEX);
  ASSERT_TRUE(vertexBuffer != nullptr);
  auto* mapped = static_cast<VaryingOrderVertex*>(vertexBuffer->map());
  ASSERT_TRUE(mapped != nullptr);
  memcpy(mapped, quadVertices, sizeof(quadVertices));
  vertexBuffer->unmap();

  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->draw(PrimitiveType::TriangleStrip, 4, 1);
  renderPass->end();

  auto commandBuffer = encoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface =
      Surface::MakeFrom(context, renderTexture->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/VaryingOrderMismatch"));
}

#if defined(TGFX_TEST_BACKEND_GL)
TGFX_TEST(GPURenderTest, OpenGLLinksUnusedVertexOutput) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  auto prologue = GLSLPrologue(gpu);
  auto vertexShader =
      gpu->createShaderModule({prologue + UNUSED_OUTPUT_VERTEX_SHADER, ShaderStage::Vertex});
  ASSERT_NE(vertexShader, nullptr);
  auto fragmentShader =
      gpu->createShaderModule({prologue + USED_INPUT_FRAGMENT_SHADER, ShaderStage::Fragment});
  ASSERT_NE(fragmentShader, nullptr);

  RenderPipelineDescriptor descriptor = {};
  Attribute position = {"inPosition", VertexFormat::Float2};
  VertexBufferLayout vertexLayout({position}, VertexStepMode::Vertex);
  descriptor.vertex.bufferLayouts = {vertexLayout};
  descriptor.vertex.module = vertexShader;
  descriptor.fragment.module = fragmentShader;

  PipelineColorAttachment colorAttachment = {};
  colorAttachment.blendEnable = false;
  descriptor.fragment.colorAttachments.push_back(colorAttachment);

  EXPECT_NE(gpu->createRenderPipeline(descriptor), nullptr);
}

TGFX_TEST(GPURenderTest, OpenGLRejectsFailedLinkWithExplicitLocations) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  auto prologue = GLSLPrologue(gpu);
  RenderPipelineDescriptor descriptor = {};
  descriptor.vertex.module =
      gpu->createShaderModule({prologue + UNUSED_OUTPUT_VERTEX_SHADER, ShaderStage::Vertex});
  // The vertex stage writes a float, while the fragment stage expects a vec2.
  descriptor.fragment.module = gpu->createShaderModule({prologue + R"(
      precision mediump float;
      in vec2 vUsed;
      out vec4 color;
      void main() { color = vec4(vUsed, 0.0, 1.0); }
  )",
                                                        ShaderStage::Fragment});
  ASSERT_TRUE(descriptor.vertex.module);
  ASSERT_TRUE(descriptor.fragment.module);
  VertexBufferLayout layout({{"inPosition", VertexFormat::Float2}});
  layout.shaderLocations = {0};
  descriptor.vertex.bufferLayouts = {layout};
  descriptor.fragment.colorAttachments.push_back({});
  EXPECT_EQ(gpu->createRenderPipeline(descriptor), nullptr);
}
#endif

TGFX_TEST(GPURenderTest, RejectsDuplicateTextureBindingsBeforeShaderOptimization) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  ASSERT_NE(CreateVaryingOrderPipeline(gpu), nullptr);
  BindingLayout layout = {};
  layout.textureSamplers.emplace_back("first", 7, ShaderVisibility::Vertex);
  layout.textureSamplers.emplace_back("second", 7, ShaderVisibility::Fragment);
  EXPECT_EQ(CreateVaryingOrderPipeline(gpu, layout), nullptr);
}

#if defined(TGFX_TEST_BACKEND_GL)
TGFX_TEST(GPURenderTest, OpenGLRejectsDuplicateActiveSamplers) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  auto prologue = GLSLPrologue(gpu);
  RenderPipelineDescriptor descriptor = {};
  descriptor.vertex.module =
      gpu->createShaderModule({prologue + UNUSED_OUTPUT_VERTEX_SHADER, ShaderStage::Vertex});
  descriptor.fragment.module = gpu->createShaderModule({prologue + R"(
      precision mediump float;
      uniform sampler2D leftImage;
      uniform sampler2D rightImage;
      out vec4 color;
      void main() { color = texture(leftImage, vec2(0.5)) + texture(rightImage, vec2(0.5)); }
  )",
                                                        ShaderStage::Fragment});
  ASSERT_TRUE(descriptor.vertex.module && descriptor.fragment.module);
  descriptor.vertex.bufferLayouts = {VertexBufferLayout({{"inPosition", VertexFormat::Float2}})};
  descriptor.fragment.colorAttachments.emplace_back();
  auto& samplers = descriptor.layout.textureSamplers;
  samplers.emplace_back("leftImage", 64, ShaderVisibility::Fragment);
  samplers.emplace_back("rightImage", 65, ShaderVisibility::Fragment);
  ASSERT_NE(gpu->createRenderPipeline(descriptor), nullptr);
  samplers[1].binding = 64;
  EXPECT_EQ(gpu->createRenderPipeline(descriptor), nullptr);
  samplers[1].binding = 65;
  samplers[1].name = "leftImage";
  EXPECT_EQ(gpu->createRenderPipeline(descriptor), nullptr);
  samplers[1].name = "unusedImage";
  EXPECT_NE(gpu->createRenderPipeline(descriptor), nullptr);
}
#endif

TGFX_TEST(GPURenderTest, RejectsForeignShaderFormats) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto backend = context->backend();
  auto gpu = context->gpu();
  struct FormatCase {
    Backend owner;
    ShaderCodeFormat format;
    const char* code;
  };
  const FormatCase formats[] = {
      {Backend::OpenGL, ShaderCodeFormat::GLSL, ORDER_VERTEX_SOURCE.glsl},
      {Backend::Metal, ShaderCodeFormat::MSL, ORDER_VERTEX_SOURCE.msl},
      {Backend::Vulkan, ShaderCodeFormat::SPIRV, nullptr},
      {Backend::WebGPU, ShaderCodeFormat::WGSL, ORDER_VERTEX_SOURCE.wgsl},
      {Backend::D3D12, ShaderCodeFormat::HLSL, ORDER_VERTEX_SOURCE.hlsl},
      {Backend::Metal, ShaderCodeFormat::METALLIB, nullptr},
      {Backend::D3D12, ShaderCodeFormat::DXBC, nullptr},
  };
  for (const auto& item : formats) {
    if (backend == item.owner) continue;
    SCOPED_TRACE(static_cast<int>(item.format));
    ShaderModuleDescriptor descriptor = {};
    descriptor.format = item.format;
    descriptor.stage = ShaderStage::Vertex;
    if (item.code) descriptor.code = item.code;
    if (item.format == ShaderCodeFormat::GLSL)
      descriptor.code = "#version 300 es\n" + descriptor.code;
    auto bytes = reinterpret_cast<const uint8_t*>(ORDER_VERTEX_SPIRV);
    descriptor.binaryData.assign(bytes, bytes + sizeof(ORDER_VERTEX_SPIRV));
    EXPECT_EQ(gpu->createShaderModule(descriptor), nullptr);

    // Keep the foreign tag but give the backend a valid native payload as a control.
    // Ignoring the tag must not pass just because the native compiler rejects foreign code.
    if (backend == Backend::OpenGL) descriptor.code = GLSLPrologue(gpu) + ORDER_VERTEX_SOURCE.glsl;
    if (backend == Backend::Metal) descriptor.code = ORDER_VERTEX_SOURCE.msl;
    if (backend == Backend::WebGPU) descriptor.code = ORDER_VERTEX_SOURCE.wgsl;
    if (backend == Backend::D3D12) descriptor.code = ORDER_VERTEX_SOURCE.hlsl;
    EXPECT_EQ(gpu->createShaderModule(descriptor), nullptr);
  }
}

// Reproduces a cross-backend rendering divergence caused by declaring one custom UBO per stage
// with distinct CPU-side binding numbers. libpag hits this today in MotionBlurFilter, where the
// vertex shader has one UBO (matrix) and the fragment shader has a different one (blur
// parameters), declared as `{{"VertexArgs", 0, Vertex}, {"FragmentArgs", 1, Fragment}}`.
//
// GL binds uniform blocks by name via `glUniformBlockBinding` at link time, so the fragment
// stage sees `FragmentArgs` at binding 1 exactly as the CPU wrote it. Before binding resolution
// was unified, SPIR-V based backends matched by numeric binding: ShaderCompiler numbered custom
// UBOs per-stage starting at 0 in source order, so the fragment stage's `FragmentArgs` ended up at
// binding 0. Metal then bound the fragment buffer at its own per-stage index 1 (what the CPU asked
// for), but the shader read index 0 and picked up garbage / the vertex buffer. The baseline
// captures the intended solid green output; a per-stage numbering leak shows up as a wildly
// different colour.
TGFX_TEST(GPURenderTest, UniformBufferBindingMismatch) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  constexpr int SIZE = 200;
  TextureDescriptor renderTextureDesc(
      SIZE, SIZE, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto renderTexture = gpu->createTexture(renderTextureDesc);
  ASSERT_TRUE(renderTexture != nullptr);

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);

  auto pipeline = CreateUniformBufferBindingPipeline(gpu, true);
  ASSERT_TRUE(pipeline != nullptr);

  RenderPassDescriptor renderPassDesc(renderTexture, LoadAction::Clear, StoreAction::Store,
                                      PMColor::Transparent());
  auto renderPass = encoder->beginRenderPass(renderPassDesc);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setPipeline(std::move(pipeline));

  // Full-screen source quad in NDC as a TriangleStrip: BL, BR, TL, TR. The vertex UBO scales it
  // to a centered 100x100 rectangle with a 50-pixel margin on each side.
  UniformBufferBindingVertex quadVertices[] = {
      {-1.0f, -1.0f},
      {1.0f, -1.0f},
      {-1.0f, 1.0f},
      {1.0f, 1.0f},
  };
  auto vertexBuffer = gpu->createBuffer(sizeof(quadVertices), GPUBufferUsage::VERTEX);
  ASSERT_TRUE(vertexBuffer != nullptr);
  auto* mappedVertices = static_cast<UniformBufferBindingVertex*>(vertexBuffer->map());
  ASSERT_TRUE(mappedVertices != nullptr);
  memcpy(mappedVertices, quadVertices, sizeof(quadVertices));
  vertexBuffer->unmap();

  // Vertex UBO: scaleAndFiller = (0.5, 0.5, 1.0, 1.0). If a binding-number mismatch causes the
  // fragment stage to accidentally read this buffer as its `color`, the output is visibly
  // different from the intended green.
  auto vertexUniformBuffer =
      gpu->createBuffer(sizeof(UniformBufferBindingVertexArgs), GPUBufferUsage::UNIFORM);
  ASSERT_TRUE(vertexUniformBuffer != nullptr);
  auto* vertexArgs = static_cast<UniformBufferBindingVertexArgs*>(vertexUniformBuffer->map());
  ASSERT_TRUE(vertexArgs != nullptr);
  vertexArgs->scaleX = 0.5f;
  vertexArgs->scaleY = 0.5f;
  vertexArgs->fillerZ = 1.0f;
  vertexArgs->fillerW = 1.0f;
  vertexUniformBuffer->unmap();

  // Fragment UBO: solid green colour.
  auto fragmentUniformBuffer =
      gpu->createBuffer(sizeof(UniformBufferBindingFragmentArgs), GPUBufferUsage::UNIFORM);
  ASSERT_TRUE(fragmentUniformBuffer != nullptr);
  auto* fragmentArgs = static_cast<UniformBufferBindingFragmentArgs*>(fragmentUniformBuffer->map());
  ASSERT_TRUE(fragmentArgs != nullptr);
  fragmentArgs->r = 0.0f;
  fragmentArgs->g = 1.0f;
  fragmentArgs->b = 0.0f;
  fragmentArgs->a = 1.0f;
  fragmentUniformBuffer->unmap();

  renderPass->setVertexBuffer(0, vertexBuffer);
  // The CPU-declared bindings (0 for vertex, 1 for fragment) are treated as global identifiers by
  // the tgfx API — the same contract GL enforces via glUniformBlockBinding. Backends that treat
  // binding numbers as per-stage indices need internal translation; that translation is what this
  // test pins down.
  renderPass->setUniformBuffer(0, vertexUniformBuffer, 0, vertexUniformBuffer->size());
  renderPass->setUniformBuffer(1, fragmentUniformBuffer, 0, fragmentUniformBuffer->size());
  renderPass->draw(PrimitiveType::TriangleStrip, 4, 1);
  renderPass->end();

  auto commandBuffer = encoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface =
      Surface::MakeFrom(context, renderTexture->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/UniformBufferBindingMismatch"));
}

// Non-GL backends validate the pipeline layout against the module's uniform slots.
// OpenGL resolves uniform blocks by name at link time.
TGFX_TEST(GPURenderTest, UniformBufferMissingDeclarationRejected) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);
  auto backend = gpu->info()->backend;

  std::shared_ptr<ShaderModule> vertexShader = nullptr;
  std::shared_ptr<ShaderModule> fragmentShader = nullptr;
  ASSERT_TRUE(CreateUniformBindingShaders(gpu, &vertexShader, &fragmentShader));

  RenderPipelineDescriptor descriptor = {};
  Attribute position = {"inPosition", VertexFormat::Float2};
  VertexBufferLayout vertexLayout({position}, VertexStepMode::Vertex);
  descriptor.vertex.bufferLayouts = {vertexLayout};
  descriptor.vertex.module = vertexShader;
  descriptor.fragment.module = fragmentShader;
  PipelineColorAttachment colorAttachment = {};
  colorAttachment.blendEnable = false;
  descriptor.fragment.colorAttachments.push_back(colorAttachment);

  // Layout intentionally omits the fragment shader's `FragmentArgs` block.
  descriptor.layout.uniformBlocks = {{"VertexArgs", 0, ShaderVisibility::Vertex}};

  auto pipeline = gpu->createRenderPipeline(descriptor);
  if (backend == Backend::OpenGL) {
    EXPECT_TRUE(pipeline != nullptr);
  } else {
    EXPECT_TRUE(pipeline == nullptr);
  }
}

// Two distinct blocks — vertex-only `VertexArgs` and fragment-only `FragmentArgs` — declared with
// the same logical binding number in the pipeline layout. Every SPIR-V backend keys its
// per-draw `setUniformBuffer(binding, ...)` off that logical number and stores at most one
// UniformSlotMapping per number, so silently accepting a duplicate would guarantee that whichever
// entry lost the tie could never receive data at draw time. The pipeline-time uniqueness check
// exists precisely to eliminate that silent misbind; OpenGL takes a different code path (a linked
// program's block-to-binding-point map has no room for the collision).
TGFX_TEST(GPURenderTest, UniformBufferDuplicateLogicalBinding) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);
  auto backend = gpu->info()->backend;

  std::shared_ptr<ShaderModule> vertexShader = nullptr;
  std::shared_ptr<ShaderModule> fragmentShader = nullptr;
  ASSERT_TRUE(CreateUniformBindingShaders(gpu, &vertexShader, &fragmentShader));

  RenderPipelineDescriptor descriptor = {};
  Attribute position = {"inPosition", VertexFormat::Float2};
  VertexBufferLayout vertexLayout({position}, VertexStepMode::Vertex);
  descriptor.vertex.bufferLayouts = {vertexLayout};
  descriptor.vertex.module = vertexShader;
  descriptor.fragment.module = fragmentShader;
  PipelineColorAttachment colorAttachment = {};
  colorAttachment.blendEnable = false;
  descriptor.fragment.colorAttachments.push_back(colorAttachment);

  // Two different blocks share logical binding 0 — the SPIR-V backends must reject this.
  descriptor.layout.uniformBlocks = {{"VertexArgs", 0, ShaderVisibility::Vertex},
                                     {"FragmentArgs", 0, ShaderVisibility::Fragment}};

  auto pipeline = gpu->createRenderPipeline(descriptor);
  if (backend == Backend::OpenGL) {
    EXPECT_TRUE(pipeline != nullptr);
  } else {
    EXPECT_TRUE(pipeline == nullptr);
  }
}

// Vertex shader declaring two uniform blocks (`PreArgs` then `SharedArgs`) so `SharedArgs`
// occupies physical slot 1 in the vertex stage, while the fragment shader declares only
// `SharedArgs` and puts it at physical slot 0. `SharedArgs` is a same-name cross-stage block
// (visibility = VertexFragment), which is the only path that produces a UniformSlotMapping with
// non-matching vertexSlot / fragmentSlot values — and, on D3D12, two CBV root parameters that
// bind different registers for the same logical binding. Both blocks are read in the vertex body
// so no driver can dead-strip PreArgs and collapse SharedArgs back to slot 0.
static constexpr char SHARED_STAGGERED_VERTEX_SHADER[] = R"(
        precision mediump float;

        in vec2 inPosition;

        layout(std140) uniform PreArgs {
            vec4 vertScale;
        };

        layout(std140) uniform SharedArgs {
            vec4 scaleAndFiller;
            vec4 color;
        };

        void main() {
            // Final scale = PreArgs.vertScale.xy * SharedArgs.scaleAndFiller.xy. CPU feeds
            // (0.5, 0.5) * (1.0, 1.0) = 0.5, producing a centered 100x100 quad. If the
            // pipeline mis-binds either block, the observable scale changes visibly.
            gl_Position =
                vec4(inPosition * vertScale.xy * scaleAndFiller.xy, 0.0, 1.0);
        }
    )";

static constexpr char SHARED_STAGGERED_FRAGMENT_SHADER[] = R"(
        precision mediump float;

        layout(std140) uniform SharedArgs {
            vec4 scaleAndFiller;
            vec4 color;
        };

        out vec4 tgfx_FragColor;

        void main() {
            tgfx_FragColor = color;
        }
    )";

// The native variants stagger the shared block's physical slot across stages on purpose: the
// vertex stage binds PreArgs at slot 0 and SharedArgs at slot 1, while the fragment stage binds
// SharedArgs at its own slot 0. That drives the vertexSlot != fragmentSlot path in
// UniformSlotMapping. Metal and D3D12 negate clip-space y (the removed translation layer's
// flip); GL/Vulkan/WebGPU pass it through.
static constexpr char STAGGERED_MSL_VERTEX_SHADER[] = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexIn {
  float2 inPosition [[attribute(0)]];
};

struct PreArgs {
  float4 vertScale;
};

struct SharedArgs {
  float4 scaleAndFiller;
  float4 color;
};

vertex float4 main0(VertexIn in [[stage_in]], constant PreArgs& preArgs [[buffer(0)]],
                    constant SharedArgs& sharedArgs [[buffer(1)]]) {
  return float4(in.inPosition.x * preArgs.vertScale.xy.x * sharedArgs.scaleAndFiller.xy.x,
                -in.inPosition.y * preArgs.vertScale.xy.y * sharedArgs.scaleAndFiller.xy.y, 0.0,
                1.0);
}
)";

static constexpr char STAGGERED_MSL_FRAGMENT_SHADER[] = R"(
#include <metal_stdlib>
using namespace metal;

struct SharedArgs {
  float4 scaleAndFiller;
  float4 color;
};

fragment float4 main0(constant SharedArgs& sharedArgs [[buffer(0)]]) {
  return sharedArgs.color;
}
)";

static const uint32_t STAGGERED_VERTEX_SPIRV[] = {
    0x07230203, 0x00010300, 0x000d000b, 0x0000002a, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0007000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000d, 0x00000012, 0x00030047,
    0x0000000b, 0x00000002, 0x00050048, 0x0000000b, 0x00000000, 0x0000000b, 0x00000000, 0x00050048,
    0x0000000b, 0x00000001, 0x0000000b, 0x00000001, 0x00050048, 0x0000000b, 0x00000002, 0x0000000b,
    0x00000003, 0x00050048, 0x0000000b, 0x00000003, 0x0000000b, 0x00000004, 0x00040047, 0x00000012,
    0x0000001e, 0x00000000, 0x00030047, 0x00000014, 0x00000002, 0x00050048, 0x00000014, 0x00000000,
    0x00000023, 0x00000000, 0x00040047, 0x00000016, 0x00000021, 0x00000000, 0x00040047, 0x00000016,
    0x00000022, 0x00000000, 0x00030047, 0x0000001c, 0x00000002, 0x00050048, 0x0000001c, 0x00000000,
    0x00000023, 0x00000000, 0x00050048, 0x0000001c, 0x00000001, 0x00000023, 0x00000010, 0x00040047,
    0x0000001e, 0x00000021, 0x00000001, 0x00040047, 0x0000001e, 0x00000022, 0x00000000, 0x00020013,
    0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017,
    0x00000007, 0x00000006, 0x00000004, 0x00040015, 0x00000008, 0x00000020, 0x00000000, 0x0004002b,
    0x00000008, 0x00000009, 0x00000001, 0x0004001c, 0x0000000a, 0x00000006, 0x00000009, 0x0006001e,
    0x0000000b, 0x00000007, 0x00000006, 0x0000000a, 0x0000000a, 0x00040020, 0x0000000c, 0x00000003,
    0x0000000b, 0x0004003b, 0x0000000c, 0x0000000d, 0x00000003, 0x00040015, 0x0000000e, 0x00000020,
    0x00000001, 0x0004002b, 0x0000000e, 0x0000000f, 0x00000000, 0x00040017, 0x00000010, 0x00000006,
    0x00000002, 0x00040020, 0x00000011, 0x00000001, 0x00000010, 0x0004003b, 0x00000011, 0x00000012,
    0x00000001, 0x0003001e, 0x00000014, 0x00000007, 0x00040020, 0x00000015, 0x00000002, 0x00000014,
    0x0004003b, 0x00000015, 0x00000016, 0x00000002, 0x00040020, 0x00000017, 0x00000002, 0x00000007,
    0x0004001e, 0x0000001c, 0x00000007, 0x00000007, 0x00040020, 0x0000001d, 0x00000002, 0x0000001c,
    0x0004003b, 0x0000001d, 0x0000001e, 0x00000002, 0x0004002b, 0x00000006, 0x00000023, 0x00000000,
    0x0004002b, 0x00000006, 0x00000024, 0x3f800000, 0x00040020, 0x00000028, 0x00000003, 0x00000007,
    0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003d,
    0x00000010, 0x00000013, 0x00000012, 0x00050041, 0x00000017, 0x00000018, 0x00000016, 0x0000000f,
    0x0004003d, 0x00000007, 0x00000019, 0x00000018, 0x0007004f, 0x00000010, 0x0000001a, 0x00000019,
    0x00000019, 0x00000000, 0x00000001, 0x00050085, 0x00000010, 0x0000001b, 0x00000013, 0x0000001a,
    0x00050041, 0x00000017, 0x0000001f, 0x0000001e, 0x0000000f, 0x0004003d, 0x00000007, 0x00000020,
    0x0000001f, 0x0007004f, 0x00000010, 0x00000021, 0x00000020, 0x00000020, 0x00000000, 0x00000001,
    0x00050085, 0x00000010, 0x00000022, 0x0000001b, 0x00000021, 0x00050051, 0x00000006, 0x00000025,
    0x00000022, 0x00000000, 0x00050051, 0x00000006, 0x00000026, 0x00000022, 0x00000001, 0x00070050,
    0x00000007, 0x00000027, 0x00000025, 0x00000026, 0x00000023, 0x00000024, 0x00050041, 0x00000028,
    0x00000029, 0x0000000d, 0x0000000f, 0x0003003e, 0x00000029, 0x00000027, 0x000100fd, 0x00010038,

};

static const uint32_t STAGGERED_FRAGMENT_SPIRV[] = {
    0x07230203, 0x00010300, 0x000d000b, 0x00000012, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0006000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x00030010, 0x00000004,
    0x00000007, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00030047, 0x0000000a, 0x00000002,
    0x00050048, 0x0000000a, 0x00000000, 0x00000023, 0x00000000, 0x00050048, 0x0000000a, 0x00000001,
    0x00000023, 0x00000010, 0x00040047, 0x0000000c, 0x00000021, 0x00000000, 0x00040047, 0x0000000c,
    0x00000022, 0x00000001, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016,
    0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040020, 0x00000008,
    0x00000003, 0x00000007, 0x0004003b, 0x00000008, 0x00000009, 0x00000003, 0x0004001e, 0x0000000a,
    0x00000007, 0x00000007, 0x00040020, 0x0000000b, 0x00000002, 0x0000000a, 0x0004003b, 0x0000000b,
    0x0000000c, 0x00000002, 0x00040015, 0x0000000d, 0x00000020, 0x00000001, 0x0004002b, 0x0000000d,
    0x0000000e, 0x00000001, 0x00040020, 0x0000000f, 0x00000002, 0x00000007, 0x00050036, 0x00000002,
    0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x00050041, 0x0000000f, 0x00000010,
    0x0000000c, 0x0000000e, 0x0004003d, 0x00000007, 0x00000011, 0x00000010, 0x0003003e, 0x00000009,
    0x00000011, 0x000100fd, 0x00010038,
};

static constexpr char STAGGERED_WGSL_VERTEX_SHADER[] = R"(
struct VertexIn {
  @location(0) inPosition: vec2f,
};

struct PreArgs {
  vertScale: vec4f,
};

struct SharedArgs {
  scaleAndFiller: vec4f,
  color: vec4f,
};

@group(0) @binding(0) var<uniform> preArgs: PreArgs;
@group(0) @binding(1) var<uniform> sharedArgs: SharedArgs;

@vertex
fn main(in: VertexIn) -> @builtin(position) vec4f {
  let scale = preArgs.vertScale.xy * sharedArgs.scaleAndFiller.xy;
  return vec4f(in.inPosition * scale, 0.0, 1.0);
}
)";

static constexpr char STAGGERED_WGSL_FRAGMENT_SHADER[] = R"(
struct SharedArgs {
  scaleAndFiller: vec4f,
  color: vec4f,
};

@group(1) @binding(0) var<uniform> sharedArgs: SharedArgs;

@fragment
fn main() -> @location(0) vec4f {
  return sharedArgs.color;
}
)";

static constexpr char STAGGERED_HLSL_VERTEX_SHADER[] = R"(
cbuffer PreArgs : register(b0) {
  float4 vertScale;
};

cbuffer SharedArgs : register(b1) {
  float4 scaleAndFiller;
  float4 color;
};

struct VSIn {
  float2 inPosition : TEXCOORD0;
};

float4 main(VSIn input) : SV_Position {
  return float4(input.inPosition.x * vertScale.x * scaleAndFiller.x,
                -input.inPosition.y * vertScale.y * scaleAndFiller.y, 0.0, 1.0);
}
)";

static constexpr char STAGGERED_HLSL_FRAGMENT_SHADER[] = R"(
cbuffer SharedArgs : register(b0) {
  float4 scaleAndFiller;
  float4 color;
};

float4 main() : SV_Target {
  return color;
}
)";

static const NativeShaderStage STAGGERED_VERTEX_SOURCE = {
    SHARED_STAGGERED_VERTEX_SHADER,
    STAGGERED_MSL_VERTEX_SHADER,
    STAGGERED_VERTEX_SPIRV,
    sizeof(STAGGERED_VERTEX_SPIRV) / sizeof(uint32_t),
    STAGGERED_WGSL_VERTEX_SHADER,
    STAGGERED_HLSL_VERTEX_SHADER,
    {{"PreArgs", 0}, {"SharedArgs", 1}}};

static const NativeShaderStage STAGGERED_FRAGMENT_SOURCE = {
    SHARED_STAGGERED_FRAGMENT_SHADER,
    STAGGERED_MSL_FRAGMENT_SHADER,
    STAGGERED_FRAGMENT_SPIRV,
    sizeof(STAGGERED_FRAGMENT_SPIRV) / sizeof(uint32_t),
    STAGGERED_WGSL_FRAGMENT_SHADER,
    STAGGERED_HLSL_FRAGMENT_SHADER,
    {{"SharedArgs", 0}}};

struct SharedStaggeredArgs {
  float scaleX;
  float scaleY;
  float fillerZ;
  float fillerW;
  float r;
  float g;
  float b;
  float a;
};

struct PreArgsData {
  float vertScaleX;
  float vertScaleY;
  float pad0;
  float pad1;
};

TGFX_TEST(GPURenderTest, UniformBufferSharedLayoutStaggeredSlots) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  constexpr int SIZE = 200;
  TextureDescriptor renderTextureDesc(
      SIZE, SIZE, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto renderTexture = gpu->createTexture(renderTextureDesc);
  ASSERT_TRUE(renderTexture != nullptr);

  std::shared_ptr<ShaderModule> vertexShader = nullptr;
  std::shared_ptr<ShaderModule> fragmentShader = nullptr;
  ASSERT_TRUE(CreateNativeShaderModules(gpu, STAGGERED_VERTEX_SOURCE, STAGGERED_FRAGMENT_SOURCE,
                                        &vertexShader, &fragmentShader));

  RenderPipelineDescriptor descriptor = {};
  Attribute position = {"inPosition", VertexFormat::Float2};
  VertexBufferLayout vertexLayout({position}, VertexStepMode::Vertex);
  descriptor.vertex.bufferLayouts = {vertexLayout};
  descriptor.vertex.module = vertexShader;
  descriptor.fragment.module = fragmentShader;
  PipelineColorAttachment colorAttachment = {};
  colorAttachment.blendEnable = false;
  descriptor.fragment.colorAttachments.push_back(colorAttachment);

  // Logical binding 10 targets vertex-only PreArgs, logical binding 0 targets the shared
  // SharedArgs (visible to both stages). Distinct logical ids and the VertexFragment visibility
  // together drive the vertexSlot != fragmentSlot path in UniformSlotMapping.
  descriptor.layout.uniformBlocks = {{"PreArgs", 10, ShaderVisibility::Vertex},
                                     {"SharedArgs", 0, ShaderVisibility::VertexFragment}};

  auto pipeline = gpu->createRenderPipeline(descriptor);
  ASSERT_TRUE(pipeline != nullptr);

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  RenderPassDescriptor renderPassDesc(renderTexture, LoadAction::Clear, StoreAction::Store,
                                      PMColor::Transparent());
  auto renderPass = encoder->beginRenderPass(renderPassDesc);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setPipeline(std::move(pipeline));

  UniformBufferBindingVertex quadVertices[] = {
      {-1.0f, -1.0f},
      {1.0f, -1.0f},
      {-1.0f, 1.0f},
      {1.0f, 1.0f},
  };
  auto vertexBuffer = gpu->createBuffer(sizeof(quadVertices), GPUBufferUsage::VERTEX);
  ASSERT_TRUE(vertexBuffer != nullptr);
  auto* mappedVertices = static_cast<UniformBufferBindingVertex*>(vertexBuffer->map());
  ASSERT_TRUE(mappedVertices != nullptr);
  memcpy(mappedVertices, quadVertices, sizeof(quadVertices));
  vertexBuffer->unmap();

  // PreArgs.vertScale.xy = (0.5, 0.5): vertex reads this as one factor of the quad scale.
  auto preBuffer = gpu->createBuffer(sizeof(PreArgsData), GPUBufferUsage::UNIFORM);
  ASSERT_TRUE(preBuffer != nullptr);
  auto* preArgs = static_cast<PreArgsData*>(preBuffer->map());
  ASSERT_TRUE(preArgs != nullptr);
  preArgs->vertScaleX = 0.5f;
  preArgs->vertScaleY = 0.5f;
  preArgs->pad0 = 0.0f;
  preArgs->pad1 = 0.0f;
  preBuffer->unmap();

  // SharedArgs feeds both stages via a single setUniformBuffer(0) call: vertex multiplies its
  // scaleAndFiller = (1.0, 1.0) into the final scale so the quad ends up centered 100x100;
  // fragment paints it blue.
  auto sharedBuffer = gpu->createBuffer(sizeof(SharedStaggeredArgs), GPUBufferUsage::UNIFORM);
  ASSERT_TRUE(sharedBuffer != nullptr);
  auto* sharedArgs = static_cast<SharedStaggeredArgs*>(sharedBuffer->map());
  ASSERT_TRUE(sharedArgs != nullptr);
  sharedArgs->scaleX = 1.0f;
  sharedArgs->scaleY = 1.0f;
  sharedArgs->fillerZ = 0.0f;
  sharedArgs->fillerW = 0.0f;
  sharedArgs->r = 0.0f;
  sharedArgs->g = 0.0f;
  sharedArgs->b = 1.0f;
  sharedArgs->a = 1.0f;
  sharedBuffer->unmap();

  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->setUniformBuffer(10, preBuffer, 0, preBuffer->size());
  renderPass->setUniformBuffer(0, sharedBuffer, 0, sharedBuffer->size());
  renderPass->draw(PrimitiveType::TriangleStrip, 4, 1);
  renderPass->end();

  auto commandBuffer = encoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface =
      Surface::MakeFrom(context, renderTexture->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  EXPECT_TRUE(Baseline::Compare(surface, "GPURenderTest/UniformBufferSharedLayoutStaggeredSlots"));
}

TGFX_TEST(GPURenderTest, GeneratedFrontFaceAndCulling) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  RenderPipelineDescriptor descriptor = {};
  ASSERT_TRUE(FacingShader::Setup(gpu, &descriptor));
  descriptor.vertex.bufferLayouts = {VertexBufferLayout({{"position", VertexFormat::Float2}})};
  descriptor.fragment.colorAttachments.emplace_back();

  // Full-screen triangles, clockwise then counterclockwise in the source's Y-down coordinates.
  constexpr std::array<float, 12> vertices = {-1, -1, 3, -1, -1, 3, -1, -1, -1, 3, 3, -1};
  auto buffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  ASSERT_NE(buffer, nullptr);
  auto data = buffer->map();
  ASSERT_NE(data, nullptr);
  memcpy(data, vertices.data(), sizeof(vertices));
  buffer->unmap();

  // Each pipeline draws two pixels. Switch winding even when culling is off.
  constexpr int width = 12;
  auto target =
      gpu->createTexture({width, 1, PixelFormat::RGBA_8888, false, 1,
                          TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING});
  ASSERT_NE(target, nullptr);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto pass = encoder->beginRenderPass(
      RenderPassDescriptor(target, LoadAction::Clear, StoreAction::Store, PMColor::Transparent()));
  ASSERT_NE(pass, nullptr);
  int x = 0;
  for (auto cull : {CullMode::Back, CullMode::None, CullMode::Front}) {
    for (auto front : {FrontFace::CW, FrontFace::CCW}) {
      descriptor.primitive = {cull, front};
      auto pipeline = gpu->createRenderPipeline(descriptor);
      ASSERT_NE(pipeline, nullptr);
      pass->setPipeline(pipeline);
      pass->setVertexBuffer(0, buffer);
      for (unsigned first : {0u, 3u}) {
        pass->setScissorRect(x++, 0, 1, 1);
        pass->draw(PrimitiveType::Triangles, 3, 1, first);
      }
    }
  }
  pass->end();
  ASSERT_EQ(gpu->queue()->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  gpu->queue()->waitUntilCompleted();
  auto surface = Surface::MakeFrom(context, target->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_NE(surface, nullptr);
  std::array<uint32_t, width> pixels = {};
  auto info = ImageInfo::Make(width, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  ASSERT_TRUE(surface->readPixels(info, pixels.data()));
  constexpr uint32_t red = 0xff0000ff;
  constexpr uint32_t green = 0xff00ff00;
  constexpr std::array<uint32_t, width> expected = {red,   0,   0, red,   red,   green,
                                                    green, red, 0, green, green, 0};
  EXPECT_EQ(pixels, expected);
}

#if defined(TGFX_USE_METAL)
// Proves the per-driver shader contract for the Metal backend: an MSL source module compiles
// through the Metal driver (no third-party compiler), entry functions are named main0, vertex
// buffers bind at the high slots the framework uses (slot 0 -> buffer index 30), attributes are
// addressed by [[attribute(N)]] with N the global attribute index, and a uniform block resolves
// by name through ShaderModuleDescriptor::uniformSlots. The same contract is documented on
// ShaderCodeFormat::MSL and RuntimeEffect.
static constexpr char MSL_SMOKE_VERTEX_SHADER[] = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexIn {
  float2 aPosition [[attribute(0)]];
  float4 aColor    [[attribute(1)]];
};

struct VertexOut {
  float4 position [[position]];
  float4 color;
};

vertex VertexOut main0(VertexIn in [[stage_in]],
                       constant float4& tint [[buffer(0)]]) {
  VertexOut out;
  // tgfx clip space is passed through unchanged; the negative y mirrors the GLSL convention the
  // precompiled artifacts produce (their SPIR-V -> MSL pass sets flip_vert_y).
  out.position = float4(in.aPosition.x, -in.aPosition.y, 0.0, 1.0);
  out.color = in.aColor * tint;
  return out;
}
)";

static constexpr char MSL_SMOKE_FRAGMENT_SHADER[] = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexOut {
  float4 position [[position]];
  float4 color;
};

fragment float4 main0(VertexOut in [[stage_in]]) {
  return in.color;
}
)";

TGFX_TEST(GPURenderTest, MetalRejectsAliasedUniformSlots) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  ShaderModuleDescriptor vertex = {};
  vertex.stage = ShaderStage::Vertex;
  vertex.format = ShaderCodeFormat::MSL;
  vertex.code = MSL_SMOKE_VERTEX_SHADER;
  vertex.uniformSlots = {{"Tint", 0}, {"Other", 0}};
  ShaderModuleDescriptor fragment = {};
  fragment.stage = ShaderStage::Fragment;
  fragment.format = ShaderCodeFormat::MSL;
  fragment.code = MSL_SMOKE_FRAGMENT_SHADER;

  RenderPipelineDescriptor descriptor = {};
  descriptor.vertex.module = gpu->createShaderModule(vertex);
  descriptor.fragment.module = gpu->createShaderModule(fragment);
  ASSERT_NE(descriptor.vertex.module, nullptr);
  ASSERT_NE(descriptor.fragment.module, nullptr);
  descriptor.vertex.bufferLayouts = {
      VertexBufferLayout({{"aPosition", VertexFormat::Float2}, {"aColor", VertexFormat::Float4}})};
  descriptor.fragment.colorAttachments.push_back({});
  descriptor.layout.uniformBlocks = {{"Tint", 0, ShaderVisibility::Vertex},
                                     {"Other", 1, ShaderVisibility::Vertex}};
  EXPECT_EQ(gpu->createRenderPipeline(descriptor), nullptr);
}

static std::shared_ptr<RenderPipeline> MakeMetalTestPipeline(GPU* gpu, std::string source,
                                                             unsigned uniformSlot,
                                                             unsigned vertexBuffer) {
  source.replace(source.find("buffer(0)"), 9, "buffer(" + std::to_string(uniformSlot) + ")");
  ShaderModuleDescriptor vertex = {};
  vertex.stage = ShaderStage::Vertex;
  vertex.format = ShaderCodeFormat::MSL;
  vertex.code = source;
  vertex.uniformSlots = {{"Tint", uniformSlot}};
  ShaderModuleDescriptor fragment = {};
  fragment.stage = ShaderStage::Fragment;
  fragment.format = ShaderCodeFormat::MSL;
  fragment.code = MSL_SMOKE_FRAGMENT_SHADER;
  RenderPipelineDescriptor descriptor = {};
  descriptor.vertex.module = gpu->createShaderModule(vertex);
  descriptor.fragment.module = gpu->createShaderModule(fragment);
  EXPECT_NE(descriptor.vertex.module, nullptr);
  EXPECT_NE(descriptor.fragment.module, nullptr);
  descriptor.vertex.bufferLayouts.resize(vertexBuffer + 1);
  descriptor.vertex.bufferLayouts[vertexBuffer] =
      VertexBufferLayout({{"aPosition", VertexFormat::Float2}, {"aColor", VertexFormat::Float4}});
  descriptor.fragment.colorAttachments.push_back({});
  descriptor.layout.uniformBlocks = {{"Tint", 0, ShaderVisibility::Vertex}};
  return gpu->createRenderPipeline(descriptor);
}

TGFX_TEST(GPURenderTest, MetalVertexBufferUniformOverlap) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  EXPECT_EQ(MakeMetalTestPipeline(gpu, MSL_SMOKE_VERTEX_SHADER, 30, 0), nullptr);
  EXPECT_EQ(MakeMetalTestPipeline(gpu, MSL_SMOKE_VERTEX_SHADER, 29, 1), nullptr);
  EXPECT_NE(MakeMetalTestPipeline(gpu, MSL_SMOKE_VERTEX_SHADER, 29, 0), nullptr);
  EXPECT_NE(MakeMetalTestPipeline(gpu, MSL_SMOKE_VERTEX_SHADER, 30, 2), nullptr);
}

TGFX_TEST(GPURenderTest, MetalVertexFunctionConstants) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  std::string source = MSL_SMOKE_VERTEX_SHADER;
  source.insert(source.find("vertex VertexOut"),
                "constant float scale [[function_constant(3)]];\n");
  auto pos = source.find(" * tint");
  auto optional = source;
  optional.insert(pos, " * (is_function_constant_defined(scale) ? scale : 1.0f)");
  EXPECT_NE(MakeMetalTestPipeline(gpu, optional, 0, 0), nullptr);
  source.insert(pos, " * scale");
  EXPECT_EQ(MakeMetalTestPipeline(gpu, source, 0, 0), nullptr);
}

TGFX_TEST(GPURenderTest, MetalMSLSourceModule) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::MSL;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.code = MSL_SMOKE_VERTEX_SHADER;
  vertexDesc.uniformSlots = {{"Tint", 0}};
  auto vertexShader = gpu->createShaderModule(vertexDesc);
  ASSERT_TRUE(vertexShader != nullptr);

  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::MSL;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.code = MSL_SMOKE_FRAGMENT_SHADER;
  auto fragmentShader = gpu->createShaderModule(fragmentDesc);
  ASSERT_TRUE(fragmentShader != nullptr);

  RenderPipelineDescriptor pipelineDesc = {};
  VertexBufferLayout vertexLayout(
      {{"aPosition", VertexFormat::Float2}, {"aColor", VertexFormat::Float4}});
  pipelineDesc.vertex.bufferLayouts = {vertexLayout};
  pipelineDesc.vertex.module = vertexShader;
  pipelineDesc.fragment.module = fragmentShader;
  pipelineDesc.fragment.colorAttachments.push_back({});
  pipelineDesc.layout.uniformBlocks = {{"Tint", 0, ShaderVisibility::Vertex}};
  auto pipeline = gpu->createRenderPipeline(pipelineDesc);
  ASSERT_TRUE(pipeline != nullptr) << "the MSL module or its uniform block did not resolve";

  auto multisampled = pipelineDesc;
  multisampled.multisample.count = 4;
  ASSERT_TRUE(gpu->createRenderPipeline(multisampled));
  multisampled.multisample.mask = 0x1;
  EXPECT_EQ(gpu->createRenderPipeline(multisampled), nullptr)
      << "A non-default Metal mask requires a fragment sample_mask output";

  constexpr int SIZE = 32;
  TextureDescriptor targetDesc(SIZE, SIZE, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto target = gpu->createTexture(targetDesc);
  ASSERT_TRUE(target != nullptr);

  struct Vertex {
    float x;
    float y;
    float r;
    float g;
    float b;
    float a;
  };
  const std::array<Vertex, 3> vertices = {{{-1.0f, -1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                           {0.0f, -1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                           {-1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f}}};
  auto vertexBuffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  ASSERT_TRUE(vertexBuffer != nullptr);
  auto* vertexData = static_cast<Vertex*>(vertexBuffer->map());
  ASSERT_TRUE(vertexData != nullptr);
  memcpy(vertexData, vertices.data(), sizeof(vertices));
  vertexBuffer->unmap();

  const std::array<float, 4> tint = {1.0f, 1.0f, 1.0f, 1.0f};
  auto uniformBuffer = gpu->createBuffer(sizeof(tint), GPUBufferUsage::UNIFORM);
  ASSERT_TRUE(uniformBuffer != nullptr);
  auto* uniformData = static_cast<float*>(uniformBuffer->map());
  ASSERT_TRUE(uniformData != nullptr);
  memcpy(uniformData, tint.data(), sizeof(tint));
  uniformBuffer->unmap();

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  RenderPassDescriptor passDesc(target, LoadAction::Clear, StoreAction::Store,
                                PMColor::Transparent());
  auto renderPass = encoder->beginRenderPass(passDesc);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setPipeline(std::move(pipeline));
  renderPass->setUniformBuffer(0, uniformBuffer, 0, sizeof(tint));
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->draw(PrimitiveType::Triangles, 3, 1);
  renderPass->end();
  auto commandBuffer = encoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface = Surface::MakeFrom(context, target->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  uint32_t topLeft = 0;
  ASSERT_TRUE(surface->readPixels(info, &topLeft, 4, 4));
  uint32_t bottomRight = 0xDEADBEEF;
  ASSERT_TRUE(surface->readPixels(info, &bottomRight, SIZE - 5, SIZE - 5));
  EXPECT_EQ(topLeft, 0xFF0000FFu) << "the MSL triangle did not cover the top-left corner";
  EXPECT_EQ(bottomRight, 0u) << "the MSL triangle covered the far corner";
}
#endif

// ---------------------------------------------------------------------------------------------
// Native shader format smoke tests. Each backend accepts only the shader code its driver can
// consume: MSL text or a metallib on Metal, SPIR-V on Vulkan, WGSL on WebGPU, HLSL or DXBC on
// D3D12. The scenarios below prove the contract end to end (module -> pipeline -> draw ->
// pixels) with one shared scene: a full-target triangle whose colour is tinted by one uniform
// block. Register each native module test only on the backend that can run it.
// ---------------------------------------------------------------------------------------------

#if defined(TGFX_USE_VULKAN)
// SPIR-V for the Vulkan case: vulkan1.1 target, entry `main`, one uniform block at set 0 /
// binding 0, vertex attributes at locations 0 and 1.
static const uint32_t SMOKE_VERTEX_SPIRV[] = {
    0x07230203, 0x00010300, 0x000d000b, 0x00000026, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0009000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000d, 0x00000012, 0x0000001b,
    0x0000001d, 0x00030047, 0x0000000b, 0x00000002, 0x00050048, 0x0000000b, 0x00000000, 0x0000000b,
    0x00000000, 0x00050048, 0x0000000b, 0x00000001, 0x0000000b, 0x00000001, 0x00050048, 0x0000000b,
    0x00000002, 0x0000000b, 0x00000003, 0x00050048, 0x0000000b, 0x00000003, 0x0000000b, 0x00000004,
    0x00040047, 0x00000012, 0x0000001e, 0x00000000, 0x00040047, 0x0000001b, 0x0000001e, 0x00000000,
    0x00040047, 0x0000001d, 0x0000001e, 0x00000001, 0x00030047, 0x0000001f, 0x00000002, 0x00050048,
    0x0000001f, 0x00000000, 0x00000023, 0x00000000, 0x00040047, 0x00000021, 0x00000021, 0x00000000,
    0x00040047, 0x00000021, 0x00000022, 0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003,
    0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004,
    0x00040015, 0x00000008, 0x00000020, 0x00000000, 0x0004002b, 0x00000008, 0x00000009, 0x00000001,
    0x0004001c, 0x0000000a, 0x00000006, 0x00000009, 0x0006001e, 0x0000000b, 0x00000007, 0x00000006,
    0x0000000a, 0x0000000a, 0x00040020, 0x0000000c, 0x00000003, 0x0000000b, 0x0004003b, 0x0000000c,
    0x0000000d, 0x00000003, 0x00040015, 0x0000000e, 0x00000020, 0x00000001, 0x0004002b, 0x0000000e,
    0x0000000f, 0x00000000, 0x00040017, 0x00000010, 0x00000006, 0x00000002, 0x00040020, 0x00000011,
    0x00000001, 0x00000010, 0x0004003b, 0x00000011, 0x00000012, 0x00000001, 0x0004002b, 0x00000006,
    0x00000014, 0x00000000, 0x0004002b, 0x00000006, 0x00000015, 0x3f800000, 0x00040020, 0x00000019,
    0x00000003, 0x00000007, 0x0004003b, 0x00000019, 0x0000001b, 0x00000003, 0x00040020, 0x0000001c,
    0x00000001, 0x00000007, 0x0004003b, 0x0000001c, 0x0000001d, 0x00000001, 0x0003001e, 0x0000001f,
    0x00000007, 0x00040020, 0x00000020, 0x00000002, 0x0000001f, 0x0004003b, 0x00000020, 0x00000021,
    0x00000002, 0x00040020, 0x00000022, 0x00000002, 0x00000007, 0x00050036, 0x00000002, 0x00000004,
    0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003d, 0x00000010, 0x00000013, 0x00000012,
    0x00050051, 0x00000006, 0x00000016, 0x00000013, 0x00000000, 0x00050051, 0x00000006, 0x00000017,
    0x00000013, 0x00000001, 0x00070050, 0x00000007, 0x00000018, 0x00000016, 0x00000017, 0x00000014,
    0x00000015, 0x00050041, 0x00000019, 0x0000001a, 0x0000000d, 0x0000000f, 0x0003003e, 0x0000001a,
    0x00000018, 0x0004003d, 0x00000007, 0x0000001e, 0x0000001d, 0x00050041, 0x00000022, 0x00000023,
    0x00000021, 0x0000000f, 0x0004003d, 0x00000007, 0x00000024, 0x00000023, 0x00050085, 0x00000007,
    0x00000025, 0x0000001e, 0x00000024, 0x0003003e, 0x0000001b, 0x00000025, 0x000100fd, 0x00010038,
};

static const uint32_t SMOKE_FRAGMENT_SPIRV[] = {
    0x07230203, 0x00010300, 0x000d000b, 0x0000000d, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0007000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x0000000b, 0x00030010,
    0x00000004, 0x00000007, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00040047, 0x0000000b,
    0x0000001e, 0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016,
    0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040020, 0x00000008,
    0x00000003, 0x00000007, 0x0004003b, 0x00000008, 0x00000009, 0x00000003, 0x00040020, 0x0000000a,
    0x00000001, 0x00000007, 0x0004003b, 0x0000000a, 0x0000000b, 0x00000001, 0x00050036, 0x00000002,
    0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x0004003d, 0x00000007, 0x0000000c,
    0x0000000b, 0x0003003e, 0x00000009, 0x0000000c, 0x000100fd, 0x00010038,

};
#endif

// Draw with one uniform block and an optional sampled texture, then read the centre pixel.
static bool RenderFullscreenTriangle(Context* context, GPU* gpu,
                                     const ShaderModuleDescriptor& vertexDesc,
                                     const ShaderModuleDescriptor& fragmentDesc,
                                     const BindingLayout& layout, const void* data, size_t size,
                                     uint32_t* centrePixel) {
  if (layout.uniformBlocks.size() != 1 || layout.textureSamplers.size() > 1) {
    return false;
  }
  auto vertexShader = gpu->createShaderModule(vertexDesc);
  if (vertexShader == nullptr) {
    return false;
  }
  auto fragmentShader = gpu->createShaderModule(fragmentDesc);
  if (fragmentShader == nullptr) {
    return false;
  }
  RenderPipelineDescriptor pipelineDesc = {};
  VertexBufferLayout vertexLayout(
      {{"aPosition", VertexFormat::Float2}, {"aColor", VertexFormat::Float4}});
  pipelineDesc.vertex.bufferLayouts = {vertexLayout};
  pipelineDesc.vertex.module = vertexShader;
  pipelineDesc.fragment.module = fragmentShader;
  pipelineDesc.fragment.colorAttachments.push_back({});
  pipelineDesc.layout = layout;
  auto pipeline = gpu->createRenderPipeline(pipelineDesc);
  if (pipeline == nullptr) {
    return false;
  }

  constexpr int SIZE = 32;
  TextureDescriptor targetDesc(SIZE, SIZE, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto target = gpu->createTexture(targetDesc);
  if (target == nullptr) {
    return false;
  }

  struct Vertex {
    float x;
    float y;
    float r;
    float g;
    float b;
    float a;
  };
  // Full-target triangle: vertices at (-1,-1), (3,-1), (-1,3) cover the whole viewport.
  const std::array<Vertex, 3> vertices = {{{-1.0f, -1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                           {3.0f, -1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                           {-1.0f, 3.0f, 1.0f, 0.0f, 0.0f, 1.0f}}};
  auto vertexBuffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  if (vertexBuffer == nullptr) {
    return false;
  }
  auto* vertexData = static_cast<Vertex*>(vertexBuffer->map());
  if (vertexData == nullptr) {
    return false;
  }
  memcpy(vertexData, vertices.data(), sizeof(vertices));
  vertexBuffer->unmap();

  auto uniformBuffer = gpu->createBuffer(size, GPUBufferUsage::UNIFORM);
  if (!uniformBuffer) {
    return false;
  }
  auto* uniformData = uniformBuffer->map();
  if (!uniformData) {
    return false;
  }
  memcpy(uniformData, data, size);
  uniformBuffer->unmap();

  std::shared_ptr<Texture> image = nullptr;
  std::shared_ptr<Sampler> sampler = nullptr;
  if (!layout.textureSamplers.empty()) {
    image = gpu->createTexture({1, 1, PixelFormat::RGBA_8888});
    sampler = gpu->createSampler({});
    if (!image || !sampler) {
      return false;
    }
    constexpr std::array<uint8_t, 4> yellow = {255, 255, 0, 255};
    gpu->queue()->writeTexture(image, Rect::MakeWH(1, 1), yellow.data(), yellow.size());
  }

  auto encoder = gpu->createCommandEncoder();
  if (encoder == nullptr) {
    return false;
  }
  RenderPassDescriptor passDesc(target, LoadAction::Clear, StoreAction::Store,
                                PMColor::Transparent());
  auto renderPass = encoder->beginRenderPass(passDesc);
  if (renderPass == nullptr) {
    return false;
  }
  renderPass->setPipeline(std::move(pipeline));
  renderPass->setUniformBuffer(layout.uniformBlocks.front().binding, uniformBuffer, 0, size);
  if (image) {
    renderPass->setTexture(layout.textureSamplers.front().binding, image, sampler);
  }
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->draw(PrimitiveType::Triangles, 3, 1);
  renderPass->end();
  auto commandBuffer = encoder->finish();
  if (commandBuffer == nullptr) {
    return false;
  }
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface = Surface::MakeFrom(context, target->getBackendTexture(), ImageOrigin::TopLeft);
  if (surface == nullptr) {
    return false;
  }
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  return surface->readPixels(info, centrePixel, SIZE / 2, SIZE / 2);
}

#if defined(TGFX_USE_VULKAN) || defined(TGFX_USE_D3D12) || defined(TGFX_USE_WEBGPU)
// Shared scene: a full-target triangle carrying a per-vertex colour, multiplied by a uniform
// tint. The caller supplies the backend-native modules; the helper wires the pipeline, draws and
// reads back the centre pixel (expected RGBA_8888 opaque red).
static bool RenderTintedFullscreenTriangle(Context* context, GPU* gpu,
                                           const ShaderModuleDescriptor& vertexDesc,
                                           const ShaderModuleDescriptor& fragmentDesc,
                                           const std::vector<BindingEntry>& uniformBlocks,
                                           uint32_t* centrePixel) {
  constexpr std::array<float, 4> tint = {1.0f, 1.0f, 1.0f, 1.0f};
  BindingLayout layout = {};
  layout.uniformBlocks = uniformBlocks;
  return RenderFullscreenTriangle(context, gpu, vertexDesc, fragmentDesc, layout, tint.data(),
                                  sizeof(tint), centrePixel);
}
#endif

#if !defined(TGFX_USE_VULKAN)
TEST(ShaderStageNamesTest, ReservedInputsFailAndLocalHintsAreRenamed) {
#if defined(TGFX_USE_WEBGPU)
  const auto& dialect = WGSLPrinter::Dialect();
  const std::string keyword = "fn";
#elif defined(TGFX_USE_METAL)
  const auto& dialect = MSLPrinter::Dialect();
  const std::string keyword = "vertex";
#elif defined(TGFX_USE_D3D12)
  const auto& dialect = HLSLPrinter::Dialect();
  const std::string keyword = "cbuffer";
#else
  const auto& dialect = GLSLPrinter::Dialect(false);
  const std::string keyword = "uniform";
#endif
  InterfaceIR declarations;
  declarations.attributes.push_back({keyword, SLType::Float2});
  StageNames names;
  std::string error;
  EXPECT_FALSE(names.build(declarations, ShaderStage::Vertex, dialect, &error));
  EXPECT_NE(error.find(keyword), std::string::npos);
  declarations.attributes.front().name += "Value";
  ASSERT_TRUE(names.build(declarations, ShaderStage::Vertex, dialect, &error));
  EXPECT_NE(names.keepOrGenerate(&keyword), keyword);
  std::string hint = keyword + "Hint";
  EXPECT_EQ(names.keepOrGenerate(&hint), hint);
  declarations.varyings.push_back({keyword, SLType::Float2});
  EXPECT_FALSE(names.build(declarations, ShaderStage::Fragment, dialect, &error));
}

// Both operands must survive compilation. Reading either slot twice gives transparent black.
// The intended difference is magenta, and the yellow texture masks out blue to give red.
static void CheckGeneratedNames(Context* context, const TextDialect& dialect,
                                StageShellPrinter printShell, const char* hint) {
  ProgramIRBuilder builder;
  builder.SetStage(ShaderStage::Vertex);
  auto position = builder.AddAttribute({"aPosition", SLType::Float2, Precision::High});
  builder.AddAttribute({"aColor", SLType::Float4, Precision::High});
  builder.StorePosition(builder.CreateConstruct(
      SLType::Float4, {position, builder.CreateConstant(0.f), builder.CreateConstant(1.f)}));

  builder.SetStage(ShaderStage::Fragment);
  builder.EnterProcessor(0);
  auto first = builder.AddOpUniform("ub_Y", SLType::Float4, ShaderStage::Fragment);
  auto second = builder.AddOpUniform("Y", SLType::Float4, ShaderStage::Fragment);
  auto tex = builder.AddSampler({builder.MangleName("X"), SLType::Texture2DSampler, 0});
  auto diff = builder.CreateBinary(IRBinaryOp::Sub, first, second, hint);
  auto uv = builder.CreateConstruct(SLType::Float2, {builder.CreateConstant(0.5f)});
  auto sample = builder.CreateTextureSample(tex, uv);
  auto sum = builder.CreateBinary(IRBinaryOp::Add, diff, diff);
  builder.StoreColorOutput(builder.CreateBinary(IRBinaryOp::Mul, sum, sample));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto& ir = builder.IR();
  std::string vs, fs, error;
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
  ASSERT_TRUE(ValidateUniformControlFlow(ir, &error)) << error;
  ProgramNames names;
  ASSERT_TRUE(ProgramBodyPrinter::Print(ir, dialect, names, &vs, &fs, &error)) << error;

  StageShellInputs inputs = {};
  inputs.interface = &ir.interface;
  inputs.caps = context->shaderCaps();
  inputs.stage = ShaderStage::Vertex;
  inputs.names = &names.vertex;
  inputs.body = vs;
  ShaderModuleDescriptor vertex = {};
  vertex.format = dialect.format;
  vertex.stage = inputs.stage;
  vertex.code = printShell(dialect, inputs);
  ASSERT_FALSE(vertex.code.empty());

  inputs.stage = ShaderStage::Fragment;
  inputs.names = &names.fragment;
  inputs.body = fs;
  ShaderModuleDescriptor fragment = {};
  fragment.format = dialect.format;
  fragment.stage = inputs.stage;
  fragment.code = printShell(dialect, inputs);
  ASSERT_FALSE(fragment.code.empty());
  if (dialect.uniformSlots[1] >= 0) {
    fragment.uniformSlots[FragmentUniformBlockName] =
        static_cast<unsigned>(dialect.uniformSlots[1]);
  }
  constexpr std::array<float, 8> data = {1, 1, 1, 1, 0, 1, 0, 0};
  uint32_t pixel = 0;
  ASSERT_TRUE(RenderFullscreenTriangle(context, context->gpu(), vertex, fragment,
                                       MakeBindingLayout(ir.interface), data.data(), sizeof(data),
                                       &pixel))
      << fragment.code;
  EXPECT_EQ(pixel, 0xFF0000FFu) << fragment.code;
}

TGFX_TEST(GPURenderTest, GeneratedShaderNamesPreserveResourceReads) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
#if defined(TGFX_USE_WEBGPU)
  CheckGeneratedNames(context, WGSLPrinter::Dialect(), WGSLPrinter::PrintStage, "X_P0_Sampler");
#elif defined(TGFX_USE_METAL)
  CheckGeneratedNames(context, MSLPrinter::Dialect(), MSLPrinter::PrintStage, "X_P0_t");
  CheckGeneratedNames(context, MSLPrinter::Dialect(), MSLPrinter::PrintStage, "X_P0_s");
#elif defined(TGFX_USE_D3D12)
  CheckGeneratedNames(context, HLSLPrinter::Dialect(), HLSLPrinter::PrintStage, "X_P0_sampler");
#else
  CheckGeneratedNames(context, GLSLPrinter::Dialect(*context->shaderCaps()),
                      GLSLPrinter::PrintStage, CUSTOM_COLOR_OUTPUT_NAME);
#endif
}
#endif

#if defined(TGFX_USE_VULKAN)
TGFX_TEST(GPURenderTest, VulkanSpirvSourceModule) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::SPIRV;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.binaryData.assign(
      reinterpret_cast<const uint8_t*>(SMOKE_VERTEX_SPIRV),
      reinterpret_cast<const uint8_t*>(SMOKE_VERTEX_SPIRV) + sizeof(SMOKE_VERTEX_SPIRV));
  vertexDesc.uniformSlots = {{"VertexArgs", 0}};

  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::SPIRV;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.binaryData.assign(
      reinterpret_cast<const uint8_t*>(SMOKE_FRAGMENT_SPIRV),
      reinterpret_cast<const uint8_t*>(SMOKE_FRAGMENT_SPIRV) + sizeof(SMOKE_FRAGMENT_SPIRV));

  uint32_t centrePixel = 0;
  ASSERT_TRUE(RenderTintedFullscreenTriangle(context, gpu, vertexDesc, fragmentDesc,
                                             {{"VertexArgs", 0, ShaderVisibility::Vertex}},
                                             &centrePixel));
  EXPECT_EQ(centrePixel, 0xFF0000FFu) << "the SPIR-V triangle did not render the tinted colour";
}
#endif

#if defined(TGFX_USE_D3D12)
TGFX_TEST(GPURenderTest, D3D12HLSLSourceModule) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  // Contract: entry `main`, cbuffer at register(b0) reported through uniformSlots, vertex inputs
  // as TEXCOORD0/TEXCOORD1 in buffer layout order, stage interface through TEXCOORD0.
  static constexpr char HLSL_VERTEX_SHADER[] = R"(
// User bindings take precedence over the SPIRV-Cross helper name.
cbuffer SPIRV_Cross_VertexInfo : register(b0) {
  float4 tint;
};

struct VSIn {
  float2 aPosition : TEXCOORD0;
  float4 aColor : TEXCOORD1;
};

struct VSOut {
  float4 position : SV_Position;
  float4 color : TEXCOORD0;
};

VSOut main(VSIn input) {
  VSOut output;
  output.position = float4(input.aPosition, 0.0, 1.0);
  output.color = input.aColor * tint;
  return output;
}
)";
  static constexpr char HLSL_FRAGMENT_SHADER[] = R"(
struct PSIn {
  float4 position : SV_Position;
  float4 color : TEXCOORD0;
};

float4 main(PSIn input) : SV_Target {
  return input.color;
}
)";
  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::HLSL;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.code = HLSL_VERTEX_SHADER;
  vertexDesc.uniformSlots = {{"SPIRV_Cross_VertexInfo", 256}};
  EXPECT_EQ(gpu->createShaderModule(vertexDesc), nullptr);
  vertexDesc.uniformSlots = {{"SPIRV_Cross_VertexInfo", 0}};

  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::HLSL;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.code = HLSL_FRAGMENT_SHADER;

  uint32_t centrePixel = 0;
  ASSERT_TRUE(RenderTintedFullscreenTriangle(
      context, gpu, vertexDesc, fragmentDesc,
      {{"SPIRV_Cross_VertexInfo", 0, ShaderVisibility::Vertex}}, &centrePixel));
  EXPECT_EQ(centrePixel, 0xFF0000FFu) << "the HLSL triangle did not render the tinted colour";
}
#endif

#if defined(TGFX_USE_WEBGPU)
TGFX_TEST(GPURenderTest, WebGPUWGSLSourceModule) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  static constexpr char WGSL_VERTEX_SHADER[] = R"(
struct VertexIn {
  @location(0) aPosition: vec2f,
  @location(1) aColor: vec4f,
};

struct VertexOut {
  @builtin(position) position: vec4f,
  @location(0) color: vec4f,
};

@group(0) @binding(0) var<uniform> tint: vec4f;

@vertex
fn main(input: VertexIn) -> VertexOut {
  var output: VertexOut;
  output.position = vec4f(input.aPosition, 0.0, 1.0);
  output.color = input.aColor * tint;
  return output;
}
)";
  static constexpr char WGSL_FRAGMENT_SHADER[] = R"(
struct VertexOut {
  @builtin(position) position: vec4f,
  @location(0) color: vec4f,
};

@fragment
fn main(input: VertexOut) -> @location(0) vec4f {
  return input.color;
}
)";
  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::WGSL;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.code = WGSL_VERTEX_SHADER;
  vertexDesc.uniformSlots = {{"Tint", 0}};

  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::WGSL;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.code = WGSL_FRAGMENT_SHADER;

  uint32_t centrePixel = 0;
  ASSERT_TRUE(RenderTintedFullscreenTriangle(context, gpu, vertexDesc, fragmentDesc,
                                             {{"Tint", 0, ShaderVisibility::Vertex}},
                                             &centrePixel));
  EXPECT_EQ(centrePixel, 0xFF0000FFu) << "the WGSL triangle did not render the tinted colour";
}
#endif

namespace {

PlacementPtr<FragmentProcessor> MakeIgnoredColor(BlockAllocator* allocator, PMColor color) {
  return ConstColorProcessor::Make(allocator, color, InputMode::Ignore);
}

// A discarded fragment makes evaluation observable even when the border overrides the color.
class DiscardingColorizer final : public FragmentProcessor {
 public:
  DEFINE_PROCESSOR_CLASS_ID
  DiscardingColorizer() : FragmentProcessor(ClassID()) {
  }

  std::string name() const override {
    return "DiscardingColorizer";
  }

  Value<Float4> emitCode(ShaderCtx& ctx) const override {
    ctx.discard(ctx.zero());
    return ctx.one();
  }
};

// A child that reads its input strictly. The retired text route always supplied vec4(1.0) when a
// parent omitted the input, so this child must build and return white in that case.
class StrictInputChild final : public FragmentProcessor {
 public:
  friend class tgfx::BlockAllocator;

  static PlacementPtr<StrictInputChild> Make(BlockAllocator* allocator) {
    return allocator->make<StrictInputChild>();
  }

  std::string name() const override {
    return "StrictInputChild";
  }

  Value<Float4> emitCode(ShaderCtx& ctx) const override {
    return ctx.input();
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID

 private:
  StrictInputChild() : FragmentProcessor(ClassID()) {
  }
};

// A parent that emits its only child without passing an input color.
class DefaultInputParent final : public FragmentProcessor {
 public:
  friend class tgfx::BlockAllocator;

  static PlacementPtr<DefaultInputParent> Make(BlockAllocator* allocator,
                                               PlacementPtr<FragmentProcessor> child) {
    return allocator->make<DefaultInputParent>(std::move(child));
  }

  std::string name() const override {
    return "DefaultInputParent";
  }

  Value<Float4> emitCode(ShaderCtx& ctx) const override {
    return emitChild(0, ctx);
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID

 private:
  explicit DefaultInputParent(PlacementPtr<FragmentProcessor> child)
      : FragmentProcessor(ClassID()) {
    registerChildProcessor(std::move(child));
  }
};

class NestedFoldProcessor final : public FragmentProcessor {
 public:
  DEFINE_PROCESSOR_CLASS_ID
  NestedFoldProcessor() : FragmentProcessor(ClassID()) {
  }

  std::string name() const override {
    return "NestedFoldProcessor";
  }

  Value<Float4> emitCode(ShaderCtx& ctx) const override {
    const auto zero = ctx.constant(0);
    const auto one = ctx.constant(1);
    const auto step = ctx.constant(0.125f);
    const auto sum = ctx.fold(zero, ctx.constant(2), step, [&](auto i, auto outer) {
      return ctx.fold(one, i, outer, [&](auto j, auto inner) {
        return ctx.when(Equal(i, j), inner, [&] { return inner + step; });
      });
    });
    return ctx.splat<Float4>(sum);
  }
};

// A sampler-free child evaluates the coordinate supplied at each tent tap.
class CoordinateChild final : public FragmentProcessor {
 public:
  friend class tgfx::BlockAllocator;

  static PlacementPtr<CoordinateChild> Make(BlockAllocator* allocator) {
    return allocator->make<CoordinateChild>();
  }

  std::string name() const override {
    return "CoordinateChild";
  }

  Value<Float4> emitCode(ShaderCtx& ctx) const override {
    const auto coordinate = ctx.textureCoord(0);
    // A center impulse makes missing coordinate overrides and stale loop bounds observable.
    const auto x = coordinate.x() - ctx.constant(0.5f);
    const auto y = coordinate.y() - ctx.constant(0.5f);
    const auto zero = ctx.constant(0.0f);
    const auto value = ctx.when(LessEqual(x * x + y * y, ctx.constant(0.25f)), zero,
                                [&] { return ctx.constant(0.5f); });
    return ctx.construct<Float4>(value, zero, zero, value);
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID

 private:
  CoordinateChild() : FragmentProcessor(ClassID()), coordTransform(Matrix::I()) {
    addCoordTransform(&coordTransform);
  }

  CoordTransform coordTransform;
};

bool RenderProcessorColor(Context* context, PlacementPtr<FragmentProcessor> processor,
                          PMColor* color, uint8_t* rawPixel = nullptr) {
  auto target = RenderTargetProxy::Make(context, 1, 1, /*alphaOnly=*/false);
  if (target == nullptr) {
    return false;
  }
  auto manager = context->drawingManager();
  manager->addOpsRenderTask(target, {}, PMColor::Transparent());
  if (!manager->fillRTWithFP(target, std::move(processor), 0)) {
    return false;
  }
  if (!context->flushAndSubmit(true)) {
    return false;
  }
  auto backing = target->getRenderTarget();
  if (backing == nullptr) {
    return false;
  }
  auto surface =
      Surface::MakeFrom(context, backing->getBackendRenderTarget(), ImageOrigin::TopLeft);
  if (surface == nullptr) {
    return false;
  }
  if (rawPixel) {
    // Conversion to float can discard the packed UDF's RGB under zero alpha.
    auto format = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
    return surface->readPixels(format, rawPixel);
  }
  *color = surface->getColor(0, 0);
  return true;
}

PlacementPtr<FragmentProcessor> MakeSingleChildXfermode(BlockAllocator* allocator, bool srcChild) {
  auto child = ConstColorProcessor::Make(allocator, PMColor::White(), InputMode::ModulateRGBA);
  if (srcChild) {
    return XfermodeFragmentProcessor::MakeFromSrcProcessor(allocator, std::move(child),
                                                           BlendMode::SrcOver);
  }
  return XfermodeFragmentProcessor::MakeFromDstProcessor(allocator, std::move(child),
                                                         BlendMode::DstOver);
}

// Compose(X(Compose(colors), blendColor), tail...): the blend of a composition with a constant
// color, followed by the given tail processors.
PlacementPtr<FragmentProcessor> MakeBlendedComposition(
    BlockAllocator* allocator, std::vector<PMColor> composedColors, PMColor blendColor,
    std::vector<PlacementPtr<FragmentProcessor>> tail) {
  std::vector<PlacementPtr<FragmentProcessor>> composed = {};
  for (auto color : composedColors) {
    composed.push_back(MakeIgnoredColor(allocator, color));
  }
  auto composition = ComposeFragmentProcessor::Make(allocator, std::move(composed));
  auto blend = XfermodeFragmentProcessor::MakeFromTwoProcessors(
      allocator, std::move(composition), MakeIgnoredColor(allocator, blendColor),
      BlendMode::SrcOver);
  std::vector<PlacementPtr<FragmentProcessor>> roots = {};
  roots.push_back(std::move(blend));
  for (auto& processor : tail) {
    roots.push_back(std::move(processor));
  }
  return ComposeFragmentProcessor::Make(allocator, std::move(roots));
}

PlacementPtr<FragmentProcessor> MakeNoise(BlockAllocator* allocator, Context* context,
                                          const Matrix* uvMatrix) {
  auto paintingData =
      std::make_unique<PerlinNoiseShader::PaintingData>(6903.0f, 0.25f, 0.25f, ISize::MakeEmpty());
  return PerlinNoiseFragmentProcessor::Make(allocator, context, PerlinNoiseType::FractalNoise, 3,
                                            false, std::move(paintingData), uvMatrix);
}

}  // namespace

TGFX_TEST(GPURenderTest, ComposeAppliesEachChildOnce) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  EXPECT_EQ(ComposeFragmentProcessor::Make(context->drawingAllocator(), {}), nullptr);
  const uint8_t expected[] = {128, 64, 32};
  for (size_t count = 1; count <= 3; ++count) {
    auto allocator = context->drawingAllocator();
    std::vector<PlacementPtr<FragmentProcessor>> children = {};
    for (size_t i = 0; i < count; ++i) {
      children.push_back(ConstColorProcessor::Make(allocator, PMColor(0.5f, 0.5f, 0.5f, 1.0f),
                                                   InputMode::ModulateRGBA));
    }
    auto processor = ComposeFragmentProcessor::Make(allocator, std::move(children));
    ASSERT_TRUE(processor != nullptr);
    uint8_t pixel[4] = {};
    ASSERT_TRUE(RenderProcessorColor(context, std::move(processor), nullptr, pixel));
    EXPECT_NEAR(pixel[0], expected[count - 1], 1) << "child count " << count;
    EXPECT_EQ(pixel[3], 255);
  }
}

// A parent that omits the child input starts that child with white, not with the parent's own
// chain color. The strict child proves the value stays valid, and the non-white parent proves the
// color does not leak into it.
TGFX_TEST(GPURenderTest, DefaultChildInputIsWhite) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto allocator = context->drawingAllocator();
  auto parent = DefaultInputParent::Make(allocator, StrictInputChild::Make(allocator));
  std::vector<PlacementPtr<FragmentProcessor>> processors = {};
  processors.push_back(MakeIgnoredColor(allocator, PMColor(0.25f, 0.125f, 0.375f, 0.5f)));
  processors.push_back(std::move(parent));
  auto processor = ComposeFragmentProcessor::Make(allocator, std::move(processors));
  ASSERT_TRUE(processor != nullptr);

  PMColor color = {};
  ASSERT_TRUE(RenderProcessorColor(context, std::move(processor), &color));
  EXPECT_EQ(color, PMColor::White());
}

// The single-child xfer forms blend the child against the chain input; only the two-child form hands
// its children the opaque input. A child that modulates RGB must therefore see white.
TGFX_TEST(GPURenderTest, SingleChildXfermodeUsesDefaultWhiteInput) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto allocator = context->drawingAllocator();

  std::vector<PlacementPtr<FragmentProcessor>> srcProcessors = {};
  srcProcessors.push_back(MakeIgnoredColor(allocator, PMColor(0.25f, 0.125f, 0.375f, 0.5f)));
  srcProcessors.push_back(MakeSingleChildXfermode(allocator, /*srcChild=*/true));
  auto srcProcessor = ComposeFragmentProcessor::Make(allocator, std::move(srcProcessors));
  ASSERT_TRUE(srcProcessor != nullptr);
  PMColor srcColor = {};
  ASSERT_TRUE(RenderProcessorColor(context, std::move(srcProcessor), &srcColor));
  EXPECT_EQ(srcColor, PMColor::White());

  // The first flush recycles its drawing buffer, so the second tree has to allocate from the new
  // buffer's allocator instead of the stale one captured before the render.
  allocator = context->drawingAllocator();
  std::vector<PlacementPtr<FragmentProcessor>> dstProcessors = {};
  dstProcessors.push_back(MakeIgnoredColor(allocator, PMColor(0.25f, 0.125f, 0.375f, 0.5f)));
  dstProcessors.push_back(MakeSingleChildXfermode(allocator, /*srcChild=*/false));
  auto dstProcessor = ComposeFragmentProcessor::Make(allocator, std::move(dstProcessors));
  ASSERT_TRUE(dstProcessor != nullptr);
  PMColor dstColor = {};
  ASSERT_TRUE(RenderProcessorColor(context, std::move(dstProcessor), &dstColor));
  EXPECT_EQ(dstColor, PMColor::White());
}

// Draw through the actual clip processors. Unequal input channels ensure that the scalar
// coverage modulates the incoming color once and preserves its premultiplication.
static void CheckClipCoverage(Context* context, PlacementPtr<FragmentProcessor> clip, int alpha) {
  ASSERT_TRUE(clip);
  auto allocator = context->drawingAllocator();
  auto input = MakeIgnoredColor(allocator, PMColor(0.8f / 3, 0, 0.8f, 0.8f));
  auto processor = FragmentProcessor::Compose(allocator, std::move(input), std::move(clip));
  PMColor color = {};
  ASSERT_TRUE(RenderProcessorColor(context, std::move(processor), &color));
  EXPECT_EQ(std::lround(color.red * 255), alpha / 3);
  EXPECT_EQ(color.green, 0);
  EXPECT_EQ(std::lround(color.blue * 255), alpha);
  EXPECT_EQ(std::lround(color.alpha * 255), alpha);
}

TGFX_TEST(GPURenderTest, AffineClipCoverage) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  // Rotate 90 degrees and scale the axes by 2 and 3. The local left edge maps to
  // device y = 0.25, a quarter pixel inside at the sample center (0.5, 0.5).
  const auto matrix = Matrix::MakeAll(0, -3, 0.5f, 2, 0, 0.25f);
  const auto rect = Rect::MakeLTRB(0, -4, 8, 4);
  const auto rounded = RRect::MakeRectXY(rect, 1, 1);
  const auto smooth = RRect::MakeRectXY(rect, 1, 1, 0.5f);
  for (bool aa : {false, true}) {
    SCOPED_TRACE(aa);
    const int alpha = aa ? 153 : 204;
    CheckClipCoverage(context, RectEffect::Make(context->drawingAllocator(), rect, matrix, aa),
                      alpha);
    CheckClipCoverage(context, RRectEffect::Make(context->drawingAllocator(), rounded, matrix, aa),
                      alpha);
    CheckClipCoverage(
        context, SmoothRRectEffect::Make(context->drawingAllocator(), smooth, matrix, aa), alpha);
  }
  // At a circular corner the sample is exactly one radius from the center (3.5, 4.5).
  auto circle = RRect::MakeOval(Rect::MakeXYWH(-1.5f, -0.5f, 10.0f, 10.0f));
  CheckClipCoverage(context,
                    RRectEffect::Make(context->drawingAllocator(), circle, Matrix::I(), true), 102);
}

TGFX_TEST(GPURenderTest, ClampedGradientSkipsBorderColorization) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  for (float t : {0.0f, 0.5f, 1.0f}) {
    SCOPED_TRACE(t);
    auto allocator = context->drawingAllocator();
    auto gradient = ClampedGradientEffect::Make(allocator, allocator->make<DiscardingColorizer>(),
                                                MakeIgnoredColor(allocator, PMColor(t, 1, 0, 1)),
                                                Color::Red(), Color::Blue());
    PMColor color = {};
    ASSERT_TRUE(RenderProcessorColor(context, std::move(gradient), &color));
    EXPECT_EQ(color, t == 0 ? PMColor::Red() : t == 1 ? PMColor::Blue() : PMColor::Transparent());
  }
}

TGFX_TEST(GPURenderTest, ClampedGradientHardStops) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  // Exercise the single, dual, binary-search and texture colorizers with distinct border stops.
  for (int count : {2, 3, 5, 20}) {
    SCOPED_TRACE(count);
    std::vector<Color> colors = {Color::Red()};
    std::vector<float> positions = {0};
    for (int i = 0; i < count; ++i) {
      colors.push_back(Color::Green());
      positions.push_back(static_cast<float>(i) / static_cast<float>(count - 1));
    }
    colors.push_back(Color::Blue());
    positions.push_back(1);
    Paint paint;
    paint.setShader(Shader::MakeLinearGradient({4, 0}, {12, 0}, colors, positions));
    auto surface = Surface::Make(context, 16, 2);
    ASSERT_TRUE(surface);
    surface->getCanvas()->drawRect(Rect::MakeWH(16, 2), paint);
    EXPECT_EQ(surface->getColor(3, 0), PMColor::Red());
    EXPECT_EQ(surface->getColor(4, 0), PMColor::Green());
    EXPECT_EQ(surface->getColor(11, 0), PMColor::Green());
    EXPECT_EQ(surface->getColor(12, 0), PMColor::Blue());
  }
}

TGFX_TEST(GPURenderTest, NestedFoldPreservesEmptyRangesAndSkippedBranches) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto processor = context->drawingAllocator()->make<NestedFoldProcessor>();
  PMColor color = {};
  ASSERT_TRUE(RenderProcessorColor(context, std::move(processor), &color));
  // Row 0 is empty. Rows 1 and 2 each add one diagonal element to the initial value.
  EXPECT_NEAR(color.alpha, 3.0f / 8.0f, 0.5f / 255.0f);
}

// Exercise both passes with a sampler-free child while changing the radius on a cached program.
TGFX_TEST(GPURenderTest, GlassUDFTentBlurKeepsGenericChildSemantics) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto proxy = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_NE(proxy, nullptr);
  auto target = proxy->getRenderTarget();
  ASSERT_NE(target, nullptr);
  for (auto field : {GlassUDFField::Refraction, GlassUDFField::EdgeLight}) {
    const bool fine = field == GlassUDFField::Refraction;
    for (auto direction : {GlassUDFBlurDirection::Horizontal, GlassUDFBlurDirection::Vertical}) {
      const bool packed = direction == GlassUDFBlurDirection::Vertical;
      std::shared_ptr<Program> cached;
      for (float radius : {0.5f, 1.0f, std::nextafter(1.0f, 2.0f), 2.5f, std::nextafter(3.0f, 2.0f),
                           3.0f, std::nextafter(3.0f, 4.0f), 5.5f, 63.0f, 64.0f, 1.5f}) {
        SCOPED_TRACE(radius);
        auto allocator = context->drawingAllocator();
        auto processor = GlassUDFTentBlurFragmentProcessor::Make(
            allocator, fine ? CoordinateChild::Make(allocator) : nullptr,
            fine ? nullptr : CoordinateChild::Make(allocator), fine ? radius : 0.0f,
            fine ? 0.0f : radius, direction, 64, packed, field);
        ASSERT_NE(processor, nullptr);
        {
          auto gp = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
          ProgramInfo info(target.get(), gp.get(), {processor.get()}, 1, nullptr,
                           BlendMode::SrcOver);
          auto program = info.getProgram();
          ASSERT_NE(program, nullptr);
          if (cached) {
            EXPECT_EQ(program, cached);
          }
          cached = program;
        }
        uint8_t pixel[4] = {};
        ASSERT_TRUE(RenderProcessorColor(context, std::move(processor), nullptr, pixel));
        // Only the center contributes. Sum the unmerged tent for an independent reference.
        float total = radius;
        for (int k = 1; k < radius; ++k) {
          total += 2.0f * (radius - k);
        }
        float actual = fine ? pixel[0] + pixel[1] / 255.0f + pixel[2] / 65025.0f : pixel[3];
        EXPECT_NEAR(actual, 127.5f * radius / total, 0.501f);
      }
    }
  }
}

namespace {
// Context owns a mutable ShaderCaps. Restrict only the submission under test and restore the
// device limits before the context returns to the pool, even on a fatal assertion.
class ScopedShaderLimits {
 public:
  explicit ScopedShaderLimits(Context* context)
      : caps(const_cast<ShaderCaps*>(context->shaderCaps())), samplers(caps->maxFragmentSamplers),
        locations(caps->maxInterStageLocations), blockSize(caps->maxUBOSize),
        uniformControlFlow(caps->requiresUniformControlFlow) {
  }

  ~ScopedShaderLimits() {
    caps->maxFragmentSamplers = samplers;
    caps->maxInterStageLocations = locations;
    caps->maxUBOSize = blockSize;
    caps->requiresUniformControlFlow = uniformControlFlow;
  }

  ScopedShaderLimits(const ScopedShaderLimits&) = delete;
  ScopedShaderLimits& operator=(const ScopedShaderLimits&) = delete;

  ShaderCaps* const caps;

 private:
  const int samplers;
  const uint32_t locations;
  const int64_t blockSize;
  const bool uniformControlFlow;
};

class CountingRuntimeEffect final : public RuntimeEffect {
 public:
  mutable int draws = 0;

  bool onDraw(CommandEncoder*, const std::vector<std::shared_ptr<Texture>>&,
              std::shared_ptr<Texture>, const Point&) const override {
    ++draws;
    return true;
  }
};
}  // namespace

TGFX_TEST(GPURenderTest, RuntimeProgramFailureLeavesEncoderUsable) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  // A bottom-left input must be flattened before the effect can run.
  auto input = RenderTargetProxy::Make(context, 4, 4, false, 1, false, ImageOrigin::BottomLeft);
  auto output = RenderTargetProxy::Make(context, 4, 4, false);
  ASSERT_TRUE(input && output);
  auto effect = std::make_shared<CountingRuntimeEffect>();
  manager->addOpsRenderTask(input, {}, PMColor::Red());
  manager->addRuntimeDrawTask(output, {{input->asTextureProxy(), nullptr}}, effect, {});
  // This pass shares the encoder with the failed conversion.
  manager->addOpsRenderTask(output, {}, PMColor::Blue());
  context->globalCache()->clearPrograms();
  {
    ScopedShaderLimits limits(context);
    limits.caps->maxFragmentSamplers = 0;
    ASSERT_TRUE(context->flushAndSubmit(true));
  }
  EXPECT_EQ(effect->draws, 0);
  auto target = output->getRenderTarget();
  ASSERT_NE(target, nullptr);
  auto surface = Surface::MakeFrom(context, target->getBackendRenderTarget(), ImageOrigin::TopLeft);
  ASSERT_NE(surface, nullptr);
  EXPECT_EQ(surface->getColor(0, 0), PMColor::Blue());

  // Retry the same conversion without clearing the program cache.
  manager->addRuntimeDrawTask(output, {{input->asTextureProxy(), nullptr}}, effect, {});
  ASSERT_TRUE(context->flushAndSubmit(true));
  EXPECT_EQ(effect->draws, 1);
}

TGFX_TEST(GPURenderTest, ImplicitDerivativesRequireUniformControlFlow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto backend = context->backend();
  EXPECT_EQ(context->shaderCaps()->requiresUniformControlFlow,
            backend == Backend::Vulkan || backend == Backend::WebGPU);
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
TGFX_TEST(GPURenderTest, RepeatLinearSamplingUsesUniformControlFlow) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  ScopedShaderLimits limits(context);
  limits.caps->requiresUniformControlFlow = true;
  auto target = RenderTargetProxy::Make(context, 4, 4, false);
  ASSERT_TRUE(target && target->getRenderTarget());
  auto allocator = context->drawingAllocator();
  for (auto mipmap : {MipmapMode::None, MipmapMode::Linear}) {
    auto proxy = context->proxyProvider()->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888,
                                                              mipmap != MipmapMode::None);
    ASSERT_TRUE(proxy && proxy->getTextureView());
    SamplingArgs args = {};
    args.sampling = SamplingOptions(FilterMode::Linear, mipmap);
    args.tileModeX = TileMode::Repeat;
    // A strict subset of the width forces a shader repeat instead of hardware wrapping.
    args.sampleArea = Rect::MakeXYWH(1, 0, 6, 8);
    auto texture = TiledTextureEffect::Make(allocator, proxy, args);
    auto gp = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
    ASSERT_TRUE(gp && texture);
    ProgramInfo info(target->getRenderTarget().get(), gp.get(), {texture.get()}, 1, nullptr,
                     BlendMode::SrcOver);
    ProgramBuilder builder(context, &info);
    ASSERT_TRUE(builder.emitAndInstallProcessors());
    const auto& ir = builder.programIR.IR();
    size_t samples = 0;
    bool hasBranch = false;
    for (const auto& node : ir.fragment.nodes) {
      if (node.kind == IRNodeKind::Sample) {
        ++samples;
      } else if (node.kind == IRNodeKind::IfBegin) {
        hasBranch = true;
      }
    }
    EXPECT_TRUE(hasBranch);
    EXPECT_GE(samples, 2u);
    std::string error;
    EXPECT_TRUE(ValidateUniformControlFlow(ir, &error)) << error;
  }
}

TGFX_TEST(GPURenderTest, DestinationSamplingPrecedesCoverageDiscard) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  ScopedShaderLimits limits(context);
  limits.caps->requiresUniformControlFlow = true;
  auto target = RenderTargetProxy::Make(context, 4, 4, false);
  ASSERT_TRUE(target && target->getRenderTarget());
  auto allocator = context->drawingAllocator();
  auto gp = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
  auto xfer =
      PorterDuffXferProcessor::Make(allocator, BlendMode::Multiply, {target->asTextureProxy(), {}});
  ASSERT_TRUE(gp && xfer);
  ProgramInfo info(target->getRenderTarget().get(), gp.get(), {}, 0, xfer.get(),
                   BlendMode::Multiply);
  ProgramBuilder builder(context, &info);
  ASSERT_TRUE(builder.emitAndInstallProcessors());
  bool sampled = false;
  bool discarded = false;
  for (const auto& node : builder.programIR.IR().fragment.nodes) {
    if (node.kind == IRNodeKind::Sample) {
      EXPECT_FALSE(discarded);
      sampled = true;
    } else if (node.kind == IRNodeKind::Discard) {
      EXPECT_TRUE(sampled);
      discarded = true;
    }
  }
  EXPECT_TRUE(discarded);
}
#endif

TGFX_TEST(GPURenderTest, VaryingLimitAllowsProgramRetry) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  EXPECT_GT(context->gpu()->limits()->maxVertexSamplers, 0);
  auto texture = context->proxyProvider()->createTextureProxy({}, 4, 4, PixelFormat::RGBA_8888);
  auto target = RenderTargetProxy::Make(context, 4, 4, false);
  ASSERT_TRUE(texture && texture->getTextureView() && target && target->getRenderTarget());
  // Per-vertex color and texture coordinates use exactly two locations.
  auto gp = AtlasTextGeometryProcessor::Make(context->drawingAllocator(), texture->getTextureView(),
                                             std::nullopt, {});
  ASSERT_TRUE(gp);
  ProgramInfo info(target->getRenderTarget().get(), gp.get(), {}, 0, nullptr, BlendMode::SrcOver);
  context->globalCache()->clearPrograms();
  ScopedShaderLimits limits(context);
  limits.caps->maxInterStageLocations = 1;
  EXPECT_EQ(info.getProgram(), nullptr);
  limits.caps->maxInterStageLocations = 2;
  EXPECT_NE(info.getProgram(), nullptr);
}

TGFX_TEST(GPURenderTest, UniformBlockLimitAllowsProgramRetry) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto proxy = RenderTargetProxy::Make(context, 4, 4, false);
  ASSERT_NE(proxy, nullptr);
  auto target = proxy->getRenderTarget();
  ASSERT_NE(target, nullptr);
  auto allocator = context->drawingAllocator();
  auto gp = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
  auto color = MakeIgnoredColor(allocator, PMColor::Red());
  ASSERT_TRUE(gp && color);
  ProgramInfo info(target.get(), gp.get(), {color.get()}, 1, nullptr, BlendMode::SrcOver);
  context->globalCache()->clearPrograms();
  {
    ScopedShaderLimits limits(context);
    limits.caps->maxUBOSize = 1;
    EXPECT_EQ(info.getProgram(), nullptr);
  }
  auto recovered = info.getProgram();
  ASSERT_NE(recovered, nullptr);
  EXPECT_EQ(info.getProgram(), recovered);
}

TGFX_TEST(GPURenderTest, SamplerLimitPreservesAdjacentDraws) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto source = Surface::Make(context, 4, 4);
  auto target = Surface::Make(context, 12, 4);
  ASSERT_TRUE(source && target);
  source->getCanvas()->clear(Color::White());
  auto image = source->makeImageSnapshot();
  ASSERT_NE(image, nullptr);
  ASSERT_TRUE(context->flushAndSubmit(true));

  // Only the middle draw samples a texture. The solid draws must survive the failed program.
  auto canvas = target->getCanvas();
  canvas->clear(Color::Transparent());
  Paint paint = {};
  paint.setColor(Color::Red());
  canvas->drawRect(Rect::MakeXYWH(0, 0, 4, 4), paint);
  canvas->drawImage(image, 4, 0);
  paint.setColor(Color::Blue());
  canvas->drawRect(Rect::MakeXYWH(8, 0, 4, 4), paint);
  context->globalCache()->clearPrograms();
  {
    ScopedShaderLimits limits(context);
    limits.caps->maxFragmentSamplers = 0;
    ASSERT_TRUE(context->flushAndSubmit(true));
  }
  EXPECT_EQ(target->getColor(2, 2), PMColor::Red());
  EXPECT_EQ(target->getColor(6, 2), PMColor::Transparent());
  EXPECT_EQ(target->getColor(10, 2), PMColor::Blue());

  canvas->drawImage(image, 4, 0);
  ASSERT_TRUE(context->flushAndSubmit(true));
  EXPECT_EQ(target->getColor(6, 2), PMColor::White());
}

TGFX_TEST_PRIVATE(GPURenderTest, ShaderResourceLimits){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto proxy = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_NE(proxy, nullptr);
  auto target = proxy->getRenderTarget();
  ASSERT_NE(target, nullptr);
  auto allocator = context->drawingAllocator();
  auto gp = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
  auto texture = TextureEffect::Make(allocator, proxy->asTextureProxy());
  auto color = MakeIgnoredColor(allocator, PMColor::Red());
  ASSERT_TRUE(gp && texture && color);
  ProgramInfo info(target.get(), gp.get(), {color.get(), texture.get()}, 2, nullptr,
                   BlendMode::SrcOver);
  ProgramBuilder builder(context, &info);
  ASSERT_TRUE(builder.emitAndInstallProcessors());
  ASSERT_EQ(info.samplerCount(), 1u);
  const auto& blocks = builder.programIR.IR().interface.uniformBlocks;
  ASSERT_EQ(blocks.size(), 2u);
  const auto largest = std::max(blocks[0].size, blocks[1].size);
  ASSERT_GT(largest, 1u);

  // The binding limit applies separately to each stage, even when both share one GPU buffer.
  auto caps = context->_shaderCaps;
  const auto saved = *caps;
  caps->maxUBOSize = largest;
  caps->maxFragmentSamplers = 1;
  EXPECT_TRUE(builder.checkResourceLimits());
  caps->maxFragmentSamplers = 0;
  EXPECT_FALSE(builder.checkResourceLimits());
  caps->maxFragmentSamplers = 1;
  caps->maxUBOSize = largest - 1;
  EXPECT_FALSE(builder.checkResourceLimits());
  *caps = saved;
})}

// The same geometry and program must pick up the current target's size and origin on every draw.
TGFX_TEST_PRIVATE(GPURenderTest, CachedProgramUsesCurrentRenderTargetAdjust){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gp = DefaultGeometryProcessor::Make(context->drawingAllocator(), PMColor::White(),
                                           AAType::None, Matrix::I(), Matrix::I());
  struct Target {
    int width;
    int height;
    ImageOrigin origin;
    std::array<float, 4> expected;
  };
  const Target targets[] = {{4, 2, ImageOrigin::TopLeft, {0.5f, -1, 1, -1}},
                            {8, 4, ImageOrigin::BottomLeft, {0.25f, -1, -0.5f, 1}}};
  std::shared_ptr<Program> cached;
  for (const auto& [width, height, origin, expected] : targets) {
    auto proxy = RenderTargetProxy::Make(context, width, height, false, 1, false, origin);
    ASSERT_NE(proxy, nullptr);
    auto target = proxy->getRenderTarget();
    ASSERT_NE(target, nullptr);
    ProgramInfo info(target.get(), gp.get(), {}, 0, nullptr, BlendMode::SrcOver);
    auto program = info.getProgram();
    ASSERT_NE(program, nullptr);
    if (cached) {
      EXPECT_EQ(program, cached);
    }
    cached = program;
    auto vertex = program->getUniformData(ShaderStage::Vertex);
    auto fragment = program->getUniformData(ShaderStage::Fragment);
    ASSERT_NE(vertex, nullptr);
    ASSERT_NE(fragment, nullptr);
    std::vector<uint8_t> v(vertex->size()), f(fragment->size());
    vertex->setBuffer(v.data());
    fragment->setBuffer(f.data());
    EXPECT_TRUE(info.writeUniformData(program.get(), vertex, fragment));
    vertex->setBuffer(nullptr);
    fragment->setBuffer(nullptr);
    const auto* adjust = vertex->findField(RTAdjustName);
    ASSERT_NE(adjust, nullptr);
    ASSERT_EQ(adjust->size, sizeof(expected));
    EXPECT_EQ(std::memcmp(v.data() + adjust->offset, expected.data(), sizeof(expected)), 0);
  }
})}

// The two children and the coverage root all declare constColor. A cache hit must write
// each value to its original owner even though the draw has a new tree and no index table.
TGFX_TEST_PRIVATE(GPURenderTest, CachedUniformOwnersFollowProcessorOrder){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  // The device pool may still hold the program from a previous run.
  context->globalCache()->clearPrograms();
  auto proxy = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_NE(proxy, nullptr);
  auto target = proxy->getRenderTarget();
  ASSERT_NE(target, nullptr);
  auto allocator = context->drawingAllocator();
  auto xfer =
      PorterDuffXferProcessor::Make(allocator, BlendMode::SrcOver, {proxy->asTextureProxy(), {}});
  for (bool explicitXfer : {false, true}) {
    std::shared_ptr<Program> cached;
    for (bool hit : {false, true}) {
      auto gp = DefaultGeometryProcessor::Make(allocator, {}, AAType::None, {}, {});
      auto first = hit ? PMColor::Blue() : PMColor::Red();
      auto second = hit ? PMColor::Red() : PMColor::Blue();
      auto color = XfermodeFragmentProcessor::MakeFromTwoProcessors(
          allocator, MakeIgnoredColor(allocator, first), MakeIgnoredColor(allocator, second),
          BlendMode::SrcOver);
      auto coverage = MakeIgnoredColor(allocator, PMColor::Green());
      ProgramInfo info(target.get(), gp.get(), {color.get(), coverage.get()}, 1,
                       explicitXfer ? xfer.get() : nullptr, BlendMode::SrcOver);
      auto program = info.getProgram();
      ASSERT_NE(program, nullptr);
      if (hit) {
        EXPECT_EQ(program, cached);
      }
      cached = program;
      auto vertex = program->getUniformData(ShaderStage::Vertex);
      auto fragment = program->getUniformData(ShaderStage::Fragment);
      ASSERT_NE(vertex, nullptr);
      ASSERT_NE(fragment, nullptr);
      std::vector<uint8_t> v(vertex->size()), f(fragment->size());
      vertex->setBuffer(v.data());
      fragment->setBuffer(f.data());
      EXPECT_TRUE(info.writeUniformData(program.get(), vertex, fragment));
      EXPECT_FALSE(vertex->hasUploadError() || fragment->hasUploadError());
      EXPECT_FALSE(vertex->hasUnwrittenMembers() || fragment->hasUnwrittenMembers());
      vertex->setBuffer(nullptr);
      fragment->setBuffer(nullptr);
      EXPECT_EQ(info.processorIndices.empty(), hit);
      EXPECT_EQ(info.getProcessorIndex(gp.get()), 0);
      EXPECT_EQ(info.getProcessorIndex(color.get()), 1);
      EXPECT_EQ(info.getProcessorIndex(color->childProcessor(0)), 2);
      EXPECT_EQ(info.getProcessorIndex(color->childProcessor(1)), 3);
      EXPECT_EQ(info.getProcessorIndex(coverage.get()), 4);
      EXPECT_EQ(info.getProcessorIndex(info.getXferProcessor()), 5);
      const PMColor expected[] = {first, second, PMColor::Green()};
      const auto& fields = fragment->byBaseName.at("constColor");
      ASSERT_EQ(fields.size(), 3u);
      for (const auto& field : fields) {
        ASSERT_GE(field.owner, 2u);
        ASSERT_LE(field.owner, 4u);
        EXPECT_EQ(std::memcmp(f.data() + field.offset, &expected[field.owner - 2], sizeof(PMColor)),
                  0);
      }
    }
  }
})}

TGFX_TEST(GPURenderTest, ProgramKeySharesSampledRGBAAndBGRA) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  auto rgba = gpu->createTexture({1, 1, PixelFormat::RGBA_8888});
  auto bgra = gpu->createTexture({1, 1, PixelFormat::BGRA_8888});
  auto alpha = gpu->createTexture({1, 1, PixelFormat::ALPHA_8});
  ASSERT_TRUE(rgba && alpha);
  if (!bgra) {
    GTEST_SKIP() << "BGRA sampling is unavailable";
  }
  BytesKey rgbaKey, bgraKey, alphaKey;
  TextureView::ComputeTextureKey(rgba, &rgbaKey);
  TextureView::ComputeTextureKey(bgra, &bgraKey);
  TextureView::ComputeTextureKey(alpha, &alphaKey);
  EXPECT_TRUE(rgbaKey == bgraKey);
  EXPECT_FALSE(rgbaKey == alphaKey);
}

namespace {
using TestPixel = std::array<uint8_t, 4>;

class TwoTextureGeometryProcessor final : public GeometryProcessor {
 public:
  TwoTextureGeometryProcessor(std::shared_ptr<Texture> first, std::shared_ptr<Texture> second,
                              bool invalidIndex = false)
      : GeometryProcessor(ClassID()), textures{std::move(first), std::move(second)},
        invalidIndex(invalidIndex) {
    setVertexAttributes({&position});
    setTextureSamplerCount(textures.size());
  }

  std::string name() const override {
    return "TwoTextureGeometryProcessor";
  }

  Result emitCode(EmitArgs& args) const override {
    auto& ctx = args.ctx;
    emitTransforms(args, ctx.coordAttribute(ShaderVar(position)));
    emitPositionIR(args, ShaderVar(position));
    ctx.toFragment();
    // Read in the opposite order to textureAt(). The weights distinguish swapped or aliased slots.
    auto uv = ctx.splat<Float2>(ctx.constant(0.5f));
    auto second = ctx.sample(ctx.samplerHandle(invalidIndex ? 2 : 1), uv);
    auto first = ctx.sample(ctx.samplerHandle(0), uv);
    return {first * ctx.constant(0.75f) + second * ctx.constant(0.25f), {}};
  }

  bool writeUndeclaredUniform = false;

  void setData(UniformData* vertex, UniformData* fragment,
               FPCoordTransformIter* transforms) const override {
    setTransformDataHelper(Matrix::I(), vertex, transforms);
    if (writeUndeclaredUniform) {
      fragment->setData("Undeclared", 1.f);
    }
  }

 private:
  DEFINE_PROCESSOR_CLASS_ID
  void onComputeProcessorKey(BytesKey* key) const override {
    key->write(static_cast<uint32_t>(invalidIndex));
  }

  std::shared_ptr<Texture> onTextureAt(size_t index) const override {
    return textures[index];
  }

  Attribute position = {"aPosition", VertexFormat::Float2};
  std::array<std::shared_ptr<Texture>, 2> textures;
  bool invalidIndex = false;
};

std::shared_ptr<Texture> MakeSamplerTexture(GPU* gpu, const TestPixel& pixel) {
  auto texture = gpu->createTexture({1, 1, PixelFormat::RGBA_8888});
  if (texture) {
    gpu->queue()->writeTexture(texture, Rect::MakeWH(1, 1), pixel.data(), pixel.size());
  }
  return texture;
}

void CheckGeometrySamplers(Context* context, const TestPixel& a, const TestPixel& b,
                           const TestPixel& expected, bool withCoverage,
                           std::shared_ptr<Program>* cached = nullptr) {
  auto gpu = context->gpu();
  auto first = MakeSamplerTexture(gpu, a);
  auto second = MakeSamplerTexture(gpu, b);
  ASSERT_TRUE(first && second);
  TwoTextureGeometryProcessor gp(first, second);
  auto target = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_TRUE(target && target->getRenderTarget());
  auto rt = target->getRenderTarget();
  BlockAllocator allocator;
  PlacementPtr<FragmentProcessor> coverage = nullptr;
  std::vector<FragmentProcessor*> processors;
  if (withCoverage) {
    auto proxy = context->proxyProvider()->createTextureProxy({}, 1, 1, PixelFormat::RGBA_8888);
    ASSERT_TRUE(proxy && proxy->getTextureView());
    const TestPixel halfAlpha = {0, 0, 0, 128};
    gpu->queue()->writeTexture(proxy->getTextureView()->getTexture(), Rect::MakeWH(1, 1),
                               halfAlpha.data(), halfAlpha.size());
    coverage = TextureEffect::Make(&allocator, proxy);
    ASSERT_TRUE(coverage);
    processors.push_back(coverage.get());
  }
  ProgramInfo info(rt.get(), &gp, std::move(processors), 0, nullptr, BlendMode::SrcOver);
  auto program = info.getProgram();
  ASSERT_NE(program, nullptr);
  if (cached != nullptr) {
    if (*cached) {
      EXPECT_EQ(program, *cached);
    }
    *cached = program;
  }
  const std::array<float, 6> vertices = {0, 0, 2, 0, 0, 2};
  auto buffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  ASSERT_NE(buffer, nullptr);
  auto memory = buffer->map();
  ASSERT_NE(memory, nullptr);
  memcpy(memory, vertices.data(), sizeof(vertices));
  buffer->unmap();
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  RenderPassDescriptor desc(rt->getRenderTexture(), LoadAction::Clear, StoreAction::Store,
                            PMColor::Transparent());
  auto pass = encoder->beginRenderPass(desc);
  ASSERT_NE(pass, nullptr);
  pass->setPipeline(program->getPipeline());
  ASSERT_TRUE(info.setUniformsAndSamplers(pass.get(), program.get()));
  pass->setVertexBuffer(0, buffer);
  pass->draw(PrimitiveType::Triangles, 3, 1);
  pass->end();
  auto commands = encoder->finish();
  ASSERT_NE(commands, nullptr);
  gpu->queue()->submit(commands);
  gpu->queue()->waitUntilCompleted();
  auto surface = Surface::MakeFrom(context, rt->getBackendRenderTarget(), ImageOrigin::TopLeft);
  ASSERT_NE(surface, nullptr);
  TestPixel actual = {};
  auto format = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  ASSERT_TRUE(surface->readPixels(format, actual.data()));
  EXPECT_EQ(actual, expected);
}
}  // namespace

TGFX_TEST(GPURenderTest, GeometrySamplersFollowTextureOrder) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  CheckGeometrySamplers(context, {255, 0, 0, 255}, {0, 255, 0, 255}, {191, 64, 0, 255}, false);
}

TGFX_TEST(GPURenderTest, GeometrySamplersPreserveFragmentBindings) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  CheckGeometrySamplers(context, {255, 0, 0, 255}, {0, 255, 0, 255}, {96, 32, 0, 128}, true);
}

TGFX_TEST(GPURenderTest, MissingUniformBlockRejectsWritesAndAllowsRetry) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto texture = MakeSamplerTexture(context->gpu(), {255, 0, 0, 255});
  ASSERT_NE(texture, nullptr);
  TwoTextureGeometryProcessor gp(texture, texture);
  auto target = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_TRUE(target && target->getRenderTarget());
  ProgramInfo info(target->getRenderTarget().get(), &gp, {}, 0, nullptr, BlendMode::SrcOver);
  context->globalCache()->clearPrograms();
  gp.writeUndeclaredUniform = true;
  EXPECT_EQ(info.getProgram(), nullptr);
  gp.writeUndeclaredUniform = false;
  auto program = info.getProgram();
  ASSERT_NE(program, nullptr);
  ASSERT_EQ(program->getUniformData(ShaderStage::Fragment), nullptr);
  gp.writeUndeclaredUniform = true;
  EXPECT_FALSE(info.prepareBindings(program.get()));
  gp.writeUndeclaredUniform = false;
  EXPECT_TRUE(info.prepareBindings(program.get()));
}

TGFX_TEST(GPURenderTest, GeometrySamplerRejectsInvalidIndex) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto texture = MakeSamplerTexture(context->gpu(), {255, 0, 0, 255});
  ASSERT_NE(texture, nullptr);
  TwoTextureGeometryProcessor gp(texture, texture, true);
  auto target = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_TRUE(target && target->getRenderTarget());
  ProgramInfo info(target->getRenderTarget().get(), &gp, {}, 0, nullptr, BlendMode::SrcOver);
  EXPECT_EQ(info.getProgram(), nullptr);
}

TGFX_TEST(GPURenderTest, GeometrySamplerCacheHitRebindsTextures) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  std::shared_ptr<Program> cached;
  CheckGeometrySamplers(context, {255, 0, 0, 255}, {0, 255, 0, 255}, {191, 64, 0, 255}, false,
                        &cached);
  ASSERT_NE(cached, nullptr);
  CheckGeometrySamplers(context, {0, 0, 255, 255}, {255, 0, 0, 255}, {64, 0, 191, 255}, false,
                        &cached);
}

TGFX_TEST(GPURenderTest, AtlasProgramKeyIgnoresTextureSizeAndIdentity) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto provider = context->proxyProvider();
  auto smallProxy = provider->createTextureProxy({}, 4, 4, PixelFormat::RGBA_8888);
  auto largeProxy = provider->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  ASSERT_TRUE(smallProxy && smallProxy->getTextureView());
  ASSERT_TRUE(largeProxy && largeProxy->getTextureView());
  auto target = RenderTargetProxy::Make(context, 4, 4, false);
  ASSERT_TRUE(target && target->getRenderTarget());
  auto rt = target->getRenderTarget();
  auto allocator = context->drawingAllocator();
  auto first = AtlasTextGeometryProcessor::Make(allocator, smallProxy->getTextureView(),
                                                PMColor::White(), {});
  auto second = AtlasTextGeometryProcessor::Make(allocator, largeProxy->getTextureView(),
                                                 PMColor::White(), {});
  ProgramInfo a(rt.get(), first.get(), {}, 0, nullptr, BlendMode::SrcOver);
  ProgramInfo b(rt.get(), second.get(), {}, 0, nullptr, BlendMode::SrcOver);
  EXPECT_EQ(a.diagnosticProgramKey(), b.diagnosticProgramKey());
  auto program = a.getProgram();
  ASSERT_NE(program, nullptr);
  EXPECT_EQ(program, b.getProgram());
}

TGFX_TEST(GPURenderTest, ProgramKeyIgnoresUnusedUVPerspective) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto proxy = RenderTargetProxy::Make(context, 1, 1, false);
  ASSERT_NE(proxy, nullptr);
  auto allocator = context->drawingAllocator();
  auto noise = MakeNoise(allocator, context, nullptr);
  ASSERT_NE(noise, nullptr);
  auto key = [&](const Matrix& uv, std::vector<FragmentProcessor*> processors) {
    auto gp =
        DefaultGeometryProcessor::Make(allocator, PMColor::White(), AAType::None, Matrix::I(), uv);
    ProgramInfo info(proxy->getRenderTarget().get(), gp.get(), processors, processors.size(),
                     nullptr, BlendMode::SrcOver);
    return info.diagnosticProgramKey();
  };
  auto perspective = Matrix::MakeAll(1, 0, 0, 0, 1, 0, 0.002f, 0, 1);
  EXPECT_EQ(key(Matrix::I(), {}), key(perspective, {}));
  EXPECT_NE(key(Matrix::I(), {noise.get()}), key(perspective, {noise.get()}));
}

// Two processors that read the same input differently must not share one program key, or the draw
// that comes second reuses the first one's shader. Each case compares the keys of two processor
// trees that differ only in the fact named by the test.
TGFX_TEST(GPURenderTest, ProgramKeySeparatesColorAndCoverageProcessors) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto proxy = RenderTargetProxy::Make(context, 1, 1, /*alphaOnly=*/false);
  ASSERT_TRUE(proxy != nullptr);
  auto allocator = context->drawingAllocator();
  auto geometryProcessor = DefaultGeometryProcessor::Make(allocator, PMColor::White(), AAType::None,
                                                          Matrix::I(), Matrix::I());
  auto color = MakeIgnoredColor(allocator, PMColor::Red());
  auto coverage = MakeIgnoredColor(allocator, PMColor::Blue());
  std::vector<FragmentProcessor*> colorOnly = {color.get()};
  std::vector<FragmentProcessor*> coverageOnly = {coverage.get()};
  ProgramInfo colorInfo(proxy->getRenderTarget().get(), geometryProcessor.get(), colorOnly,
                        /*numColorProcessors=*/1, /*xferProcessor=*/nullptr, BlendMode::SrcOver);
  ProgramInfo coverageInfo(proxy->getRenderTarget().get(), geometryProcessor.get(), coverageOnly,
                           /*numColorProcessors=*/0, /*xferProcessor=*/nullptr, BlendMode::SrcOver);
  ProgramInfo sameBoundaryInfo(
      proxy->getRenderTarget().get(), geometryProcessor.get(), coverageOnly,
      /*numColorProcessors=*/0, /*xferProcessor=*/nullptr, BlendMode::SrcOver);

  // computeProgramKey() is private; the diagnostic form carries the same cache identity as a
  // comparable string, which is all the equality checks below need.
  EXPECT_FALSE(colorInfo.diagnosticProgramKey() == coverageInfo.diagnosticProgramKey());
  EXPECT_TRUE(coverageInfo.diagnosticProgramKey() == sameBoundaryInfo.diagnosticProgramKey());
}

TGFX_TEST(GPURenderTest, ProgramKeySeparatesPipelineStates) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto proxy = RenderTargetProxy::Make(context, 1, 1, /*alphaOnly=*/false);
  ASSERT_TRUE(proxy != nullptr);
  auto allocator = context->drawingAllocator();
  auto geometryProcessor = DefaultGeometryProcessor::Make(allocator, PMColor::White(), AAType::None,
                                                          Matrix::I(), Matrix::I());
  auto color = MakeIgnoredColor(allocator, PMColor::Red());
  std::vector<FragmentProcessor*> processors = {color.get()};
  ProgramInfo baseInfo(proxy->getRenderTarget().get(), geometryProcessor.get(), processors,
                       /*numColorProcessors=*/1, /*xferProcessor=*/nullptr, BlendMode::SrcOver);
  auto copyOfBase = baseInfo;
  EXPECT_TRUE(copyOfBase.diagnosticProgramKey() == baseInfo.diagnosticProgramKey());

  auto culledInfo = baseInfo;
  culledInfo.setCullMode(CullMode::Front);
  EXPECT_FALSE(culledInfo.diagnosticProgramKey() == baseInfo.diagnosticProgramKey());

  auto maskedInfo = baseInfo;
  maskedInfo.setColorWriteMask(ColorWriteMask::RED);
  EXPECT_FALSE(maskedInfo.diagnosticProgramKey() == baseInfo.diagnosticProgramKey());

  auto depthStencil = baseInfo.getDepthStencil();
  depthStencil.depthWriteEnabled = true;
  auto depthInfo = baseInfo;
  depthInfo.setDepthStencil(depthStencil);
  EXPECT_FALSE(depthInfo.diagnosticProgramKey() == baseInfo.diagnosticProgramKey());
}

TGFX_TEST(GPURenderTest, ProgramKeySeparatesComposeTreeShapes) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto allocator = context->drawingAllocator();
  // Compose(X(Compose(a, b), c), d, e) against Compose(X(Compose(a, b, c), d), e): both trees
  // list the same processors in the same pre-order, but the blend reads c in the first and d in
  // the second.
  std::vector<PlacementPtr<FragmentProcessor>> firstTail = {};
  firstTail.push_back(MakeIgnoredColor(allocator, PMColor(1.0f, 1.0f, 0.0f)));
  firstTail.push_back(LumaFragmentProcessor::Make(allocator));
  auto first = MakeBlendedComposition(allocator, {PMColor::Red(), PMColor::Green()},
                                      PMColor::Blue(), std::move(firstTail));
  std::vector<PlacementPtr<FragmentProcessor>> secondTail = {};
  secondTail.push_back(LumaFragmentProcessor::Make(allocator));
  auto second =
      MakeBlendedComposition(allocator, {PMColor::Red(), PMColor::Green(), PMColor::Blue()},
                             PMColor(1.0f, 1.0f, 0.0f), std::move(secondTail));
  ASSERT_TRUE(first != nullptr && second != nullptr);

  BytesKey firstKey = {};
  BytesKey secondKey = {};
  first->computeProcessorKey(context, &firstKey);
  second->computeProcessorKey(context, &secondKey);
  EXPECT_FALSE(firstKey == secondKey);
}

TGFX_TEST(GPURenderTest, ProgramKeySeparatesShaderLocalPerspective) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto allocator = context->drawingAllocator();
  auto affine = MakeNoise(allocator, context, nullptr);
  Matrix perspective = Matrix::MakeAll(1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.002f, 0.0f, 1.0f);
  auto projected = MakeNoise(allocator, context, &perspective);
  ASSERT_TRUE(affine != nullptr && projected != nullptr);

  BytesKey affineKey = {};
  BytesKey projectedKey = {};
  affine->computeProcessorKey(context, &affineKey);
  projected->computeProcessorKey(context, &projectedKey);
  EXPECT_FALSE(affineKey == projectedKey);
}

TGFX_TEST(GPURenderTest, TextureGrainKeySeparatesPerspective) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto allocator = context->drawingAllocator();
  auto perspective = Matrix::MakeAll(1, 0, 0, 0, 1, 0, 0.002f, 0, 1);
  auto affine = TextureGrainNoiseFragmentProcessor::Make(allocator, context, {}, Matrix::I());
  auto projected = TextureGrainNoiseFragmentProcessor::Make(allocator, context, {}, perspective);
  ASSERT_TRUE(affine != nullptr && projected != nullptr);
  BytesKey a = {};
  BytesKey b = {};
  affine->computeProcessorKey(context, &a);
  projected->computeProcessorKey(context, &b);
  EXPECT_FALSE(a == b);
}

}  // namespace tgfx
