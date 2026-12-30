/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>

namespace tgfx {

/// The single source of binding and naming constants for the shader pipeline. The shader build
/// tool and the runtime both include this header, so the two can never drift apart. The header is
/// deliberately self-contained: plain constants only, no runtime types. The names live in the
/// tgfx namespace directly (their original home) so consumers keep spelling them unqualified.

/// Metal fragment shaders supporting a programmable sample mask use this function constant
/// index for MultisampleDescriptor::mask.
inline constexpr uint32_t SampleMaskFunctionConstantIndex = 1024;

/// The name of the uniform block every vertex stage declares.
inline constexpr char VertexUniformBlockName[] = "VertexUniformBlock";

/// The name of the uniform block every fragment stage declares.
inline constexpr char FragmentUniformBlockName[] = "FragmentUniformBlock";

/// The vertex uniform that maps positions to clip space. It is registered before the processor
/// guard so it is never mangled.
inline constexpr char RTAdjustName[] = "tgfx_RTAdjust";

/// The uniform names the geometry and layer processors register their color and coordinate
/// transform under; the declaration side and the upload side both spell them from here.
inline constexpr char COLOR[] = "Color";
inline constexpr char MATRIX[] = "Matrix";

/// The name of the fragment color output. Every text language spells it the same way, so the stage
/// printers and the text builder name it from here instead of reaching into each other's headers.
inline constexpr char CUSTOM_COLOR_OUTPUT_NAME[] = "tgfx_FragColor";

// Descriptor set indices. The runtime pipelines build the same three descriptor sets / bind groups
// for every shader form (one per uniform block plus one for the textures): vertex UBO in set 0,
// fragment UBO in set 1, textures in set 2. The framebuffer-fetch variants add the subpass input
// in a fourth set (see FBF_INPUT_ATTACHMENT_SET below). Changing a value changes the resource
// layout every compiled shader was built against, so it is a bundle format change too: bump the
// bundle version when that happens.
inline constexpr int VERTEX_UBO_DESCRIPTOR_SET = 0;
inline constexpr int FRAGMENT_UBO_DESCRIPTOR_SET = 1;
inline constexpr int TEXTURE_DESCRIPTOR_SET = 2;

// The framebuffer-fetch subpass input of the framebuffer-fetch variants. Those variants only
// enter the Metal and GLES forms; Vulkan is excluded from them, so the value never collides with
// the texture set's bindings.
inline constexpr int FBF_INPUT_ATTACHMENT_SET = 3;

/// The binding of the vertex uniform block inside its descriptor set.
inline constexpr int VERTEX_UBO_BINDING_POINT = 0;

/// The binding of the fragment uniform block inside its descriptor set.
inline constexpr int FRAGMENT_UBO_BINDING_POINT = 1;

/// The starting binding index of the WebGPU sampler packing: textures and their paired samplers
/// are numbered from this index in pairs. The tool's rewrite and the runtime path must agree.
inline constexpr int WEBGPU_TEXTURE_BINDING_START = 0;

// D3DCompile and the offline HLSL translator both target shader model 5.0.
inline constexpr uint32_t D3D12_SM50_CBUFFER_SLOTS = 14;

namespace SamplerContract {

// These targets use the index in the combined texture list as the hardware sampler index.
inline constexpr uint32_t MetalSlots = 16;
inline constexpr uint32_t D3D12Slots = 16;

// The prefix of every ordinary texture sampler: TextureSampler_<N>, with N dense from zero in
// declaration order. The runtime emitter and the shader sources both spell it from here.
constexpr const char* TextureSamplerPrefix = "TextureSampler_";

// Ordinary texture bindings use the generic TextureSampler_<N> pattern; the name below carries
// dedicated meaning and appears verbatim in the shaders, the runtime emitters, and the uniform
// writers. Declaring a new semantic sampler means adding it here and to the shader that reads it.
constexpr const char* DstTexture = "DstTextureSampler";

}  // namespace SamplerContract

}  // namespace tgfx
