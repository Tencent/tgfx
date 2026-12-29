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
#include "tgfx/gpu/RenderPipeline.h"

namespace tgfx {

// Explicit entries replace the flattened ordinal. They never advance the next implicit
// attribute to the end of a sparse range. No allocation is needed for dense layouts.
inline bool ValidateVertexLayouts(const VertexDescriptor& vertex, uint32_t limit = 0,
                                  bool matchByName = false) {
  size_t count = 0;
  bool explicitLocations = false;
  for (const auto& layout : vertex.bufferLayouts) {
    count += layout.attributes.size();
    size_t offset = 0;
    for (const auto& attr : layout.attributes) {
      const auto width = attr.size();
      if (width == 0 || width > layout.stride - offset) {
        LOGE("Vertex attribute '%s' at byte %zu with width %zu exceeds stride %zu.",
             attr.name().c_str(), offset, width, layout.stride);
        return false;
      }
      offset += width;
    }
    if (layout.shaderLocations.empty()) continue;
    if (layout.shaderLocations.size() != layout.attributes.size()) {
      LOGE("shaderLocations (%zu) and attributes (%zu) disagree.", layout.shaderLocations.size(),
           layout.attributes.size());
      return false;
    }
    explicitLocations = true;
  }
  // OpenGL can discard unused attributes on the by-name path.
  if (!explicitLocations && matchByName) return true;
  if (limit && count > limit) {
    LOGE("Vertex attribute count %zu exceeds the device limit %u.", count, limit);
    return false;
  }
  if (!explicitLocations) return true;
  std::unordered_set<uint32_t> used;
  uint32_t ordinal = 0;
  for (const auto& layout : vertex.bufferLayouts) {
    for (size_t i = 0; i < layout.attributes.size(); ++i, ++ordinal) {
      const auto slot = layout.shaderLocations.empty() ? ordinal : layout.shaderLocations[i];
      if (limit && slot >= limit) {
        LOGE("Vertex attribute location %u must be below %u.", slot, limit);
        return false;
      }
      if (!used.insert(slot).second) {
        LOGE("Duplicate vertex attribute location %u.", slot);
        return false;
      }
    }
  }
  return true;
}

}  // namespace tgfx
