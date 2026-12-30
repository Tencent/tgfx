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

#include <optional>
#include <unordered_set>
#include "core/utils/Log.h"
#include "tgfx/gpu/RenderPipeline.h"

namespace tgfx {

inline bool HasExplicitVertexLocations(const VertexDescriptor& vertex) {
  for (const auto& layout : vertex.bufferLayouts) {
    if (!layout.shaderLocations.empty()) return true;
  }
  return false;
}

struct ResolvedVertexAttribute {
  const Attribute& attribute;
  uint32_t bufferIndex;
  uint32_t location;
  size_t offset;
};

// Walk layouts after their location counts have been checked. Explicit locations replace the
// ordinal for just one attribute. Always advance both counters before backend-specific filtering.
class VertexAttributeCursor {
 public:
  explicit VertexAttributeCursor(const VertexDescriptor& vertex) : layouts(vertex.bufferLayouts) {
  }

  std::optional<ResolvedVertexAttribute> next() {
    while (bufferIndex < layouts.size()) {
      const auto& layout = layouts[bufferIndex];
      if (index < layout.attributes.size()) {
        const auto& attribute = layout.attributes[index];
        const auto location =
            layout.shaderLocations.empty() ? ordinal : layout.shaderLocations[index];
        ResolvedVertexAttribute result = {attribute, bufferIndex, location, offset};
        ++index;
        ++ordinal;
        offset += attribute.size();
        return result;
      }
      ++bufferIndex;
      index = 0;
      offset = 0;
    }
    return std::nullopt;
  }

 private:
  const std::vector<VertexBufferLayout>& layouts;
  uint32_t bufferIndex = 0;
  uint32_t ordinal = 0;
  size_t index = 0;
  size_t offset = 0;
};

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
  VertexAttributeCursor cursor(vertex);
  while (auto input = cursor.next()) {
    const auto slot = input->location;
    if (limit && slot >= limit) {
      LOGE("Vertex attribute location %u must be below %u.", slot, limit);
      return false;
    }
    if (!used.insert(slot).second) {
      LOGE("Duplicate vertex attribute location %u.", slot);
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
