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

#pragma once

#include <memory>
#include <utility>
#include "gpu/FilterEvaluationContext.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/proxies/TextureProxy.h"
#include "tgfx/core/Image.h"

namespace tgfx {

/**
 * Materializes a filter output window through an optional request-scoped cache. On a shared
 * attempt failure it retries with the caller-provided per-tile bounds so one tile's failure does
 * not poison the remaining evaluation group.
 */
template <typename LockProxy, typename MakeProcessor, typename ComputeFallback>
PlacementPtr<FragmentProcessor> MaterializeFilterWindow(
    const Image* source, const void* producer, const FPArgs& args, const SamplingOptions& sampling,
    const Rect& dstBounds, const Rect& clipBounds, LockProxy&& lockProxy,
    MakeProcessor&& makeProcessor, ComputeFallback&& computeFallback) {
  auto context = args.filterContext;
  if (context != nullptr && context->hasError()) {
    return nullptr;
  }
  auto mipmapped = source->hasMipmaps() && sampling.mipmapMode != MipmapMode::None;
  TPArgs tpArgs(args.context, args.renderFlags, mipmapped, args.drawScale);
  tpArgs.filterContext = context;
  auto catchSharedFailure = context != nullptr && !args.materializationRect.isEmpty();
  FilterEvaluationContext::Scope sharedAttempt(catchSharedFailure ? context : nullptr);
  FilterWindowKey key = {};
  std::shared_ptr<TextureProxy> textureProxy = nullptr;
  if (context != nullptr) {
    key = MakeImageFilterWindowKey(producer, source, dstBounds, tpArgs);
    textureProxy = context->findTexture(key);
  }
  if (textureProxy == nullptr) {
    textureProxy = lockProxy(dstBounds, tpArgs);
    if (textureProxy != nullptr && context != nullptr) {
      if (sharedAttempt.failed()) {
        textureProxy = nullptr;
      } else {
        context->addTexture(key, textureProxy);
      }
    }
  }
  if (textureProxy != nullptr) {
    sharedAttempt.dismiss();
    return makeProcessor(std::move(textureProxy), dstBounds, clipBounds);
  }
  sharedAttempt.dismiss();
  if (args.materializationRect.isEmpty()) {
    return nullptr;
  }
  if (context != nullptr) {
    context->markFallback();
  }
  Rect fallbackBounds = {};
  Rect fallbackClip = {};
  if (!computeFallback(&fallbackBounds, &fallbackClip)) {
    return nullptr;
  }
  FilterEvaluationContext localContext = {};
  TPArgs tileArgs = tpArgs;
  tileArgs.filterContext = &localContext;
  auto tileProxy = lockProxy(fallbackBounds, tileArgs);
  if (tileProxy == nullptr || localContext.hasError()) {
    return nullptr;
  }
  return makeProcessor(std::move(tileProxy), fallbackBounds, fallbackClip);
}

}  // namespace tgfx
