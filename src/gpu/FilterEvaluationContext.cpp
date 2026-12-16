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
#include <algorithm>
#include <utility>
#include "core/utils/Log.h"
#include "gpu/TPArgs.h"
#include "tgfx/core/Image.h"
#include "tgfx/gpu/Context.h"

namespace tgfx {

bool FilterWindowKey::operator==(const FilterWindowKey& other) const {
  return producer == other.producer && source == other.source && sourceRect == other.sourceRect &&
         recordedRect == other.recordedRect && width == other.width && height == other.height &&
         scale == other.scale && mipmapped == other.mipmapped && alphaOnly == other.alphaOnly &&
         colorSpace == other.colorSpace && renderFlags == other.renderFlags &&
         copyFilterMode == other.copyFilterMode && backingFit == other.backingFit;
}

FilterWindowKey FilterWindowKey::Make(const Spec& spec) {
  FilterWindowKey key = {};
  key.producer = spec.producer;
  key.source = spec.source;
  key.sourceRect = spec.sourceRect;
  key.recordedRect = spec.recordedRect;
  key.width = spec.width;
  key.height = spec.height;
  key.scale = spec.scale;
  key.mipmapped = spec.mipmapped;
  key.alphaOnly = spec.owner != nullptr && spec.owner->isAlphaOnly();
  key.colorSpace = spec.owner != nullptr ? spec.owner->colorSpace().get() : nullptr;
  key.renderFlags = spec.renderFlags;
  key.copyFilterMode = spec.copyFilterMode;
  key.backingFit = spec.backingFit;
  return key;
}

bool FilterWindowCacheKey::operator==(const FilterWindowCacheKey& other) const {
  return producer == other.producer && source == other.source && rect == other.rect &&
         matrix == other.matrix && scale == other.scale &&
         maximumTextureDimension == other.maximumTextureDimension;
}

FilterEvaluationContext::Scope::Scope(FilterEvaluationContext* context) : context(context) {
  if (context != nullptr) {
    context->failureScopes.push_back(0);
  }
}

FilterEvaluationContext::Scope::~Scope() {
  if (context == nullptr || context->failureScopes.empty()) {
    return;
  }
  auto scopeFailed = context->failureScopes.back() != 0;
  context->failureScopes.pop_back();
  if (dismissed || !scopeFailed) {
    return;
  }
  if (!context->failureScopes.empty()) {
    context->failureScopes.back() = 1;
  } else {
    context->failed = true;
  }
}

bool FilterEvaluationContext::Scope::failed() const {
  return context != nullptr && context->hasError();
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

const std::any* FilterEvaluationContext::findWindowPlan(const FilterWindowCacheKey& key) const {
  for (const auto& entry : windowPlans) {
    if (entry.key == key) {
      return &entry.plan;
    }
  }
  return nullptr;
}

void FilterEvaluationContext::addWindowPlan(const FilterWindowCacheKey& key, std::any plan) {
  for (auto& entry : windowPlans) {
    if (entry.key == key) {
      entry.plan = std::move(plan);
      return;
    }
  }
  windowPlans.push_back({key, std::move(plan)});
}

void FilterEvaluationContext::reportError(const std::string& message) {
  if (failureScopes.empty()) {
    failed = true;
  } else {
    failureScopes.back() = 1;
  }
  if (std::find(reportedErrors.begin(), reportedErrors.end(), message) != reportedErrors.end()) {
    return;
  }
  reportedErrors.push_back(message);
  LOGE("%s", message.c_str());
}

bool FilterEvaluationContext::hasError() const {
  return failureScopes.empty() ? failed : failureScopes.back() != 0;
}

FilterWindowKey MakeImageFilterWindowKey(const void* producer, const Image* source,
                                         const Rect& renderBounds, const TPArgs& args) {
  FilterWindowKey::Spec spec = {};
  spec.producer = producer;
  spec.source = source;
  spec.owner = source;
  spec.sourceRect = renderBounds;
  spec.recordedRect = renderBounds;
  auto scaledBounds = renderBounds;
  if (args.drawScale < 1.0f) {
    scaledBounds.scale(args.drawScale, args.drawScale);
  }
  scaledBounds.roundOut();
  spec.width = static_cast<int>(scaledBounds.width());
  spec.height = static_cast<int>(scaledBounds.height());
  spec.scale = args.drawScale;
  spec.mipmapped = args.mipmapped;
  spec.renderFlags = args.renderFlags;
  spec.copyFilterMode = FilterMode::Nearest;
  spec.backingFit = args.backingFit;
  return FilterWindowKey::Make(spec);
}

void ReportFilterError(FilterEvaluationContext* context, const std::string& message) {
  if (context != nullptr) {
    context->reportError(message);
  } else {
    LOGE("%s", message.c_str());
  }
}

}  // namespace tgfx
