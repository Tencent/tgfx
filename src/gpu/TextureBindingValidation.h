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

#include <unordered_set>
#include "core/utils/Log.h"
#include "tgfx/gpu/GPULimits.h"
#include "tgfx/gpu/RenderPipeline.h"

namespace tgfx {

// Each logical texture binding must resolve to a single physical unit, even if a driver
// optimizes one of the declared samplers away. Uniform buffers have a separate namespace.
// Supply a slot count only when both stages use the same dense physical numbering.
inline bool ValidateTextureBindings(const BindingLayout& layout, const GPULimits& limits,
                                    size_t slotCount = 0) {
  if (slotCount && layout.textureSamplers.size() > slotCount) {
    LOGE("Texture binding %u requires sampler slot %zu, but only %zu slots are available.",
         layout.textureSamplers[slotCount].binding, slotCount, slotCount);
    return false;
  }
  size_t vertex = 0;
  size_t fragment = 0;
  std::unordered_set<unsigned> seen;
  for (const auto& entry : layout.textureSamplers) {
    if (entry.visibility & ShaderVisibility::Vertex) ++vertex;
    if (entry.visibility & ShaderVisibility::Fragment) ++fragment;
    if (layout.textureSamplers.size() > 1 && !seen.insert(entry.binding).second) {
      LOGE("Duplicate texture binding %u.", entry.binding);
      return false;
    }
  }
  const auto vertexLimit =
      limits.maxVertexSamplers >= 0 ? limits.maxVertexSamplers : limits.maxSamplersPerShaderStage;
  const auto fragmentLimit = limits.maxSamplersPerShaderStage;
  if ((limits.maxVertexSamplers == 0 && vertex != 0) ||
      (vertexLimit > 0 && vertex > static_cast<size_t>(vertexLimit)) ||
      (fragmentLimit > 0 && fragment > static_cast<size_t>(fragmentLimit))) {
    LOGE("Texture sampler count exceeds device limits (vertex %zu/%d, fragment %zu/%d).", vertex,
         vertexLimit, fragment, fragmentLimit);
    return false;
  }
  return true;
}

}  // namespace tgfx
