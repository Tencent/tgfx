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
 * For a texture sampler at index K in the layout, use these physical slots in the shader.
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
   * The intended shader stage. OpenGL uses it to select the shader type. A backend may defer
   * stage checks to pipeline creation, so this field must agree with the supplied shader.
   */
  ShaderStage stage = ShaderStage::Vertex;

  /**
   * Pre-compiled shader binary for the binary formats (SPIRV, METALLIB, DXBC). Ignored by the
   * text formats.
   */
  std::vector<uint8_t> binaryData = {};

  /**
   * Uniform-block name to physical binding slot. For every non-GLSL format, list all uniform
   * blocks used by the stage. Pipeline creation checks the supplied metadata against the layout.
   * A block omitted from both cannot be detected by that check. OpenGL binds blocks by name.
   * The key is the uniform block name declared by the shader and must match the entry in
   * RenderPipelineDescriptor::layout.uniformBlocks that feeds this block.
   * For SPIRV and WGSL, the value is the binding number alone. The shader must use descriptor
   * set (Vulkan) or bind group (WebGPU) 0 for vertex blocks and 1 for fragment blocks.
   * For MSL/METALLIB use the `[[buffer(N)]]` index and for HLSL/DXBC the `b{N}` register.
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
   * An empty map falls back to the attribute names in the vertex layouts. Leave it empty for
   * shaders that declare their own locations. Other backends ignore this field.
   */
  std::map<unsigned, std::string> glAttributeNames = {};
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
