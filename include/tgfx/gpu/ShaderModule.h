/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

/**
 * Describes the payload carried by a ShaderModuleDescriptor. Each value names what the payload
 * actually is; the backend accepts only the formats its driver can compile or load natively and
 * rejects everything else with an error. tgfx never translates between formats at runtime, so a
 * custom shader must be provided in the native form of the backend that will execute it:
 *   - OpenGL accepts GLSL text.
 *   - Metal accepts MSL text or METALLIB.
 *   - Vulkan accepts SPIRV.
 *   - WebGPU accepts WGSL text.
 *   - D3D12 accepts HLSL text or DXBC.
 *
 * K is the zero-based position of a sampler in BindingLayout::textureSamplers. The logical
 * BindingEntry::binding used by RenderPass::setTexture can differ from K.
 * Vulkan uses a combined sampler at set 2, binding K. WebGPU uses group 2 with texture binding
 * 2*K and sampler binding 2*K+1. Metal uses texture(K) and sampler(K), or the hardcoded index
 * passed to setTexture when the sampler layout is empty. D3D12 uses registers tK and sK.
 * OpenGL resolves each active sampler by name.
 */
enum class ShaderCodeFormat {
  /**
   * GLSL text source in `code`, compiled by the OpenGL driver. Only the OpenGL backend accepts it.
   */
  GLSL,
  /**
   * Pre-compiled SPIR-V binary in `binaryData`, loaded directly by the Vulkan backend. The driver
   * cannot compile text, so GLSL must be translated offline (for example with
   * `glslc --target-env=vulkan1.1`).
   * Validate external modules for the target Vulkan environment before loading them.
   * The runtime checks the byte count and module header only.
   */
  SPIRV,
  /**
   * Metal Shading Language text source in `code`, compiled by the Metal driver at runtime. The
   * entry functions must be named `main0`, and each module carries one stage, so vertex and
   * fragment sources are supplied as separate descriptors.
   */
  MSL,
  /**
   * WebGPU Shading Language text source in `code`, compiled by the browser.
   */
  WGSL,
  /**
   * Pre-compiled Metal library (metallib) binary in `binaryData`, loaded without compilation.
   */
  METALLIB,
  /**
   * HLSL text source in `code`, compiled at runtime by the system D3DCompiler (`D3DCompile`). The
   * entry function must be named `main`. A cbuffer may bind any `register(bN)` it likes as long
   * as uniformSlots reports that N under the block name. Texture samplers must use `(t{K}, s{K})`
   * where K is the entry's index in RenderPipelineDescriptor::layout.textureSamplers, and vertex
   * inputs use TEXCOORD{N}. N is the explicit shaderLocations entry when supplied, otherwise
   * the attribute's global index across vertex buffer layouts.
   */
  HLSL,
  /**
   * Pre-compiled DXBC bytecode in `binaryData`, shipped to the pipeline without compilation.
   */
  DXBC,
};

/**
 * ShaderModuleDescriptor describes the properties required to create a ShaderModule.
 */
class ShaderModuleDescriptor {
 public:
  /**
   * The shader text source for the text formats (GLSL, MSL, WGSL, HLSL). Ignored by the binary
   * formats (SPIRV, METALLIB, DXBC), which read binaryData instead.
   */
  std::string code;

  /**
   * The shader stage must match the payload. OpenGL uses it to select the shader type. D3D12
   * uses it to select the HLSL profile and reflect vertex inputs. Some backends defer stage
   * checks until pipeline creation.
   */
  ShaderStage stage = ShaderStage::Vertex;

  /**
   * Pre-compiled shader binary for the binary formats (SPIRV, METALLIB, DXBC). Ignored by the
   * text formats.
   */
  std::vector<uint8_t> binaryData = {};

  /**
   * Uniform-block name to physical binding slot. For every non-GLSL format, list all uniform
   * blocks used by the stage. OpenGL ignores this map and binds blocks by name.
   * Pipeline creation requires a one-to-one match by name between this map and the entries in
   * RenderPipelineDescriptor::layout.uniformBlocks visible to this stage. Physical slots must
   * be unique within a stage and may be reused across stages. A block omitted from both the
   * map and the layout cannot be detected by this check.
   * For SPIRV and WGSL, the value is the binding number alone. The shader must use descriptor
   * set (Vulkan) or bind group (WebGPU) 0 for vertex blocks and 1 for fragment blocks.
   * For MSL/METALLIB use the `[[buffer(N)]]` index and for HLSL/DXBC the `b{N}` register.
   * Metal vertex buffers use indices 30 - i for nonempty vertex buffer layouts at index i.
   * A vertex uniform must use an index in [0, 30] not occupied by such a layout. Empty layouts
   * reserve no index. A fragment uniform may reuse a vertex buffer index.
   * HLSL and unreflected DXBC accept b0 through b13. Higher registers require a matching
   * space-zero constant buffer in shader model 5.1 DXBC reflection.
   */
  std::map<std::string, unsigned> uniformSlots = {};

  /**
   * Whether the Metal fragment function writes the pipeline mask to `[[sample_mask]]`.
   * Set this for both MSL and METALLIB when the function implements the mask contract.
   * Leaving it false makes a pipeline that needs a non-default
   * mask fail at creation instead of silently drawing with every sample enabled.
   */
  bool sampleMaskOutput = false;

  /**
   * The payload format. Defaults to GLSL text source, which only the OpenGL backend accepts.
   * Every other backend rejects a module whose format is left unset, so a descriptor bound for
   * Metal, Vulkan, WebGPU or D3D12 must name the native format of that backend explicitly.
   */
  ShaderCodeFormat format = ShaderCodeFormat::GLSL;

  /**
   * Maps each vertex input's base location to its name in the emitted desktop GLSL source.
   * Generated GLSL 150 uses this map because the source lacks explicit location qualifiers.
   * If any vertex buffer supplies shaderLocations, OpenGL binds these names before linking.
   * A nonempty map must cover all active inputs with unique names. Every mapped location must
   * exist in the vertex layouts and fit the device limit. Matrices and arrays use one name at
   * their base location, with consecutive layout slots for all active columns and elements.
   * A mismatch fails pipeline creation. An empty map uses the layout names as a fallback.
   * Leave it empty for shaders that declare their own locations. Other backends ignore this map.
   */
  std::map<unsigned, std::string> glAttributeNames = {};

  /**
   * Generated GL vertex shaders pass Y-down clip positions through to OpenGL's Y-up window
   * coordinates. Reverse the native winding test for these modules only. Leave this false
   * for native GLSL using OpenGL's front-face convention.
   */
  bool glFlipFrontFace = false;
};

/**
 * ShaderModule is an internal object that serves as a container for shader code, allowing it to
 * be submitted to the GPU for execution within a pipeline.
 */
class ShaderModule {
 public:
  virtual ~ShaderModule() = default;
};
}  // namespace tgfx
