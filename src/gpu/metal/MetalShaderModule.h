/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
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

#include <Metal/Metal.h>
#include <memory>
#include <string>
#include <unordered_map>
#include "MetalResource.h"
#include "gpu/UniformSlotShaderModule.h"
#include "tgfx/gpu/ShaderModule.h"

namespace tgfx {

class MetalGPU;

// Vertex buffers are bound at high Metal buffer indices (starting from this value and counting
// down), while uniform buffers produced by SPIRV-Cross occupy the low indices (0, 1, ...).
// This separation avoids index collisions in cross-compiled (GLSL -> SPIR-V -> MSL) pipelines,
// where uniform buffer bindings are auto-assigned from 0. The same strategy is used by MoltenVK
// and Google Dawn (WebGPU). Metal supports up to 31 buffer slots per shader stage.
static constexpr unsigned VertexBufferIndexStart = 30;

// Metal supports up to 31 vertex attributes (indices 0 through 30).
static constexpr unsigned MaxVertexAttributes = 31;

/**
 * Metal shader module implementation. It loads a precompiled metallib binary or compiles MSL text,
 * and both paths use `main0` as the entry function name (the offline toolchain's naming, which
 * MetalRenderPipeline looks up). A per-pipeline sample mask reaches the shader through a function
 * constant, so it only works when the fragment source declares the `[[sample_mask]]` output; a
 * binary library carries no source to inspect and reports false.
 */
class MetalShaderModule : public UniformSlotShaderModule, public MetalResource {
 public:
  static std::shared_ptr<MetalShaderModule> Make(MetalGPU* gpu,
                                                 const ShaderModuleDescriptor& descriptor);

  /**
   * Returns the Metal library containing the compiled shader.
   */
  id<MTLLibrary> metalLibrary() const {
    return library;
  }

  /**
   * Returns the shader stage (vertex or fragment) of this module.
   */
  ShaderStage stage() const {
    return _stage;
  }

  /**
   * Whether the fragment source declares the `[[sample_mask]]` output the pipeline writes its
   * sample mask through. See ShaderBindingContract.h for SampleMaskFunctionConstantIndex.
   */
  bool hasSampleMaskOutput() const {
    return sampleMaskOutput;
  }

 protected:
  void onRelease(MetalGPU* gpu) override;

 private:
  MetalShaderModule(MetalGPU* gpu, const ShaderModuleDescriptor& descriptor);
  ~MetalShaderModule() override = default;

  id<MTLLibrary> library = nil;
  ShaderStage _stage = ShaderStage::Vertex;
  bool sampleMaskOutput = false;

  friend class MetalGPU;
};

}  // namespace tgfx
