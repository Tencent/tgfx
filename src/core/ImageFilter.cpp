/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "tgfx/core/ImageFilter.h"
#include "gpu/DrawingManager.h"
#include "gpu/RenderContext.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/FragmentProcessorBuildState.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"

namespace tgfx {
Rect ImageFilter::filterBounds(const Rect& rect, MapDirection mapDirection) const {
  auto result = onFilterBounds(rect, mapDirection);
  result.roundOut();
  return result;
}

Rect ImageFilter::onFilterBounds(const Rect& rect, MapDirection) const {
  return rect;
}

std::shared_ptr<TextureProxy> ImageFilter::lockTextureProxy(std::shared_ptr<Image> source,
                                                            const Rect& renderBounds,
                                                            const TPArgs& args) const {

  auto scaledBounds = renderBounds;
  if (args.drawScale < 1.0f) {
    scaledBounds.scale(args.drawScale, args.drawScale);
  }
  scaledBounds.roundOut();

  auto textureScaleX = scaledBounds.width() / renderBounds.width();
  auto textureScaleY = scaledBounds.height() / renderBounds.height();
  auto renderTarget = RenderTargetProxy::Make(
      args.context, static_cast<int>(scaledBounds.width()), static_cast<int>(scaledBounds.height()),
      source->isAlphaOnly(), 1, args.mipmapped, ImageOrigin::TopLeft, args.backingFit);
  if (renderTarget == nullptr) {
    return nullptr;
  }
  FPArgs fpArgs(args.context, args.renderFlags,
                Rect::MakeWH(renderTarget->width(), renderTarget->height()),
                std::max(textureScaleX, textureScaleY));
  FragmentProcessorBuildState buildState(args.context);
  fpArgs.fpBuildState = &buildState;
  // This offscreen pass has its own sampler budget, but it belongs to the draw that requested the
  // texture, so it shares that draw's baked results.
  FragmentProcessorMaterializationState localMaterializationState;
  fpArgs.materializationState =
      args.materializationState != nullptr ? args.materializationState : &localMaterializationState;
  Matrix matrix = Matrix::MakeTrans(renderBounds.left, renderBounds.top);
  matrix.preScale(1.0f / textureScaleX, 1.0f / textureScaleY);
  buildState.pushFrame();
  auto processor =
      asFragmentProcessor(std::move(source), fpArgs, {}, SrcRectConstraint::Fast, &matrix);
  if (processor == nullptr || buildState.failed() || buildState.overflowed()) {
    buildState.cancelFrame();
    return nullptr;
  }
  if (!buildState.finishFrame(processor->estimatedTotalTextureSamplers())) {
    return nullptr;
  }
  auto drawingManager = args.context->drawingManager();
  if (!drawingManager->fillRTWithFP(renderTarget, std::move(processor), args.renderFlags)) {
    return nullptr;
  }
  return renderTarget->asTextureProxy();
}

bool ImageFilter::applyCropRect(const Rect& srcRect, Rect* dstRect, const Rect* clipBounds) const {
  *dstRect = onFilterBounds(srcRect, MapDirection::Forward);
  if (clipBounds) {
    if (!dstRect->intersect(*clipBounds)) {
      return false;
    }
  }
  dstRect->roundOut();
  return true;
}

PlacementPtr<FragmentProcessor> ImageFilter::makeFPFromTextureProxy(
    std::shared_ptr<Image> source, const FPArgs& args, const SamplingOptions& sampling,
    const SrcRectConstraint constraint, const Matrix* uvMatrix) const {
  auto inputBounds = Rect::MakeWH(source->width(), source->height());
  auto clipBounds = args.drawRect;
  if (uvMatrix) {
    clipBounds = uvMatrix->mapRect(clipBounds);
  }
  Rect dstBounds = {};
  if (!applyCropRect(inputBounds, &dstBounds, &clipBounds)) {
    return nullptr;
  }
  auto isAlphaOnly = source->isAlphaOnly();
  auto mipmapped = source->hasMipmaps() && sampling.mipmapMode != MipmapMode::None;
  TPArgs tpArgs(args.context, args.renderFlags, mipmapped, args.drawScale, BackingFit::Approx,
                args.materializationState);
  auto textureProxy = lockTextureProxy(std::move(source), dstBounds, tpArgs);
  if (textureProxy == nullptr) {
    return nullptr;
  }
  auto fpMatrix = Matrix::MakeTrans(-dstBounds.x(), -dstBounds.y());
  fpMatrix.postScale(static_cast<float>(textureProxy->width()) / dstBounds.width(),
                     static_cast<float>(textureProxy->height()) / dstBounds.height());
  if (uvMatrix != nullptr) {
    fpMatrix.preConcat(*uvMatrix);
  }
  SamplingArgs samplingArgs = {TileMode::Decal, TileMode::Decal, sampling, constraint};
  auto allocator = args.context->drawingAllocator();
  if (dstBounds.contains(clipBounds)) {
    return TextureEffect::Make(allocator, std::move(textureProxy), samplingArgs, &fpMatrix,
                               isAlphaOnly);
  }
  return TiledTextureEffect::Make(allocator, std::move(textureProxy), samplingArgs, &fpMatrix,
                                  isAlphaOnly);
}
}  // namespace tgfx
