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

// Each logical texture binding must resolve to a single physical unit, even if a driver
// optimizes one of the declared samplers away. Uniform buffers have a separate namespace.
inline bool ValidateTextureBindings(const BindingLayout& layout) {
  if (layout.textureSamplers.size() < 2) return true;
  std::unordered_set<unsigned> seen;
  for (const auto& entry : layout.textureSamplers) {
    if (!seen.insert(entry.binding).second) {
      LOGE("Duplicate texture binding %u.", entry.binding);
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
