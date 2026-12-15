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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/FilterEvaluationContext.h"
#include <utility>
#include "core/utils/Log.h"

namespace tgfx {

bool FilterWindowKey::operator==(const FilterWindowKey& other) const {
  return producer == other.producer && source == other.source && sourceRect == other.sourceRect &&
         recordedRect == other.recordedRect && width == other.width && height == other.height &&
         scale == other.scale && mipmapped == other.mipmapped && alphaOnly == other.alphaOnly &&
         colorSpace == other.colorSpace && renderFlags == other.renderFlags &&
         copyFilterMode == other.copyFilterMode;
}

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
    reportError("Filter evaluation failed to create an intermediate window texture.");
    return;
  }
  entries.push_back({key, std::move(texture)});
}

void FilterEvaluationContext::reportError(const std::string& message) {
  if (failed) {
    return;
  }
  failed = true;
  LOGE("%s", message.c_str());
}

void ReportFilterError(FilterEvaluationContext* context, const std::string& message) {
  if (context != nullptr) {
    context->reportError(message);
  } else {
    LOGE("%s", message.c_str());
  }
}

}  // namespace tgfx
