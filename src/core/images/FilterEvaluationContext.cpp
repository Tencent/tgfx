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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "FilterEvaluationContext.h"
#include <utility>
#include "core/utils/Log.h"
#include "gpu/proxies/TextureProxy.h"

namespace tgfx {

std::shared_ptr<TextureProxy> FilterEvaluationContext::findTexture(
    const FilterWindowKey& key) const {
  for (const auto& entry : entries) {
    if (entry.key == key) {
      return entry.texture;
    }
  }
  return nullptr;
}

void FilterEvaluationContext::addTexture(const FilterWindowKey& key,
                                         std::shared_ptr<TextureProxy> texture) {
  if (texture == nullptr) {
    reportError("Filter evaluation failed to create an intermediate texture.");
    return;
  }
  entries.push_back({key, std::move(texture)});
  bounds.push_back(key.sourceRect);
}

void FilterEvaluationContext::reportError(const char* message) {
  if (failed) {
    return;
  }
  failed = true;
  LOGE("%s", message == nullptr ? "Filter evaluation failed." : message);
}

}  // namespace tgfx
