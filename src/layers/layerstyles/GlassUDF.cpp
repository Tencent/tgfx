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

#include "GlassUDF.h"
#include <algorithm>
#include <cmath>
#include "gpu/DrawingManager.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "layers/processors/GlassUDFTentBlurFragmentProcessor.h"
#include "tgfx/gpu/Context.h"

namespace tgfx {

float CalculateGlassUDFScale(float maxDimension, float minDimension, float maxAllowedDimension,
                             float minShortSideTexels) {
  if (!(maxDimension > 0.0f) || !(minDimension > 0.0f) || !(maxAllowedDimension > 0.0f) ||
      !(minShortSideTexels >= 0.0f) || !std::isfinite(maxDimension) ||
      !std::isfinite(minDimension) || !std::isfinite(maxAllowedDimension) ||
      !std::isfinite(minShortSideTexels)) {
    return 0.0f;
  }
  auto maxScale = maxAllowedDimension / maxDimension;
  auto scale = std::min(1.0f, maxScale);
  if (minDimension * scale < minShortSideTexels) {
    scale = std::min(maxScale, minShortSideTexels / minDimension);
  }
  return scale;
}

bool GlassUDFRequest::isValid() const {
  if (source == nullptr || coreWidth <= 0 || coreHeight <= 0 || textureRect.isEmpty()) {
    return false;
  }
  return std::isfinite(radius.x) && std::isfinite(radius.y) && radius.x > 0.0f && radius.y > 0.0f &&
         radius.x <= static_cast<float>(GlassUDFMaxTentRadius) &&
         radius.y <= static_cast<float>(GlassUDFMaxTentRadius);
}

std::shared_ptr<TextureProxy> GenerateGlassUDFTexture(Context* context,
                                                      const GlassUDFRequest& request) {
  if (context == nullptr || !request.isValid()) {
    return nullptr;
  }
  auto& textureRect = request.textureRect;
  auto& radius = request.radius;
  auto maxTextureDimension = context->gpu()->limits()->maxTextureDimension2D;
  auto textureWidth = static_cast<int>(std::round(textureRect.width()));
  auto textureHeight = static_cast<int>(std::round(textureRect.height()));
  if (textureWidth <= 0 || textureHeight <= 0 || textureWidth > maxTextureDimension ||
      textureHeight > maxTextureDimension) {
    return nullptr;
  }
  SamplingArgs samplingArgs = {TileMode::Decal, TileMode::Decal,
                               SamplingOptions(FilterMode::Linear), SrcRectConstraint::Fast};
  auto allocator = context->drawingAllocator();
  float verticalHalo = std::ceil(radius.y) + 1.0f;
  auto horizontalRect = textureRect.makeOutset(0.0f, verticalHalo);
  horizontalRect.roundOut();
  auto horizontalHeight = static_cast<int>(std::round(horizontalRect.height()));
  if (horizontalHeight <= 0 || horizontalHeight > maxTextureDimension) {
    return nullptr;
  }
  auto horizontalTarget = RenderTargetProxy::Make(context, textureWidth, horizontalHeight, false, 1,
                                                  false, ImageOrigin::TopLeft, BackingFit::Exact);
  if (horizontalTarget == nullptr) {
    return nullptr;
  }
  float horizontalHalo = std::ceil(radius.x) + 1.0f;
  auto sourceDrawRect =
      Rect::MakeLTRB(-horizontalHalo, -1.0f, static_cast<float>(textureWidth) + horizontalHalo,
                     static_cast<float>(horizontalHeight) + 1.0f);
  // Resample the source to the core density first, then take the sampling window (textureRect plus
  // blur halos) out of it. Only the window is rasterized, because the full core can exceed the
  // texture limit at high zoom. Doing the resample before the window matters: its grid is then a
  // layer-wide constant, so every window lands on the same grid with the same phase. Resampling a
  // window instead ties the grid phase to the window's origin and size, and neighbouring cells
  // along one straight edge would then disagree on the field, which shows up as the edge light
  // changing width from one cell to the next.
  auto coreImage = request.source->makeScaled(request.coreWidth, request.coreHeight,
                                              SamplingOptions(FilterMode::Linear));
  if (coreImage == nullptr) {
    return nullptr;
  }
  auto coreWindowUDF =
      Rect::MakeLTRB(textureRect.left - horizontalHalo, horizontalRect.top - 1.0f,
                     textureRect.left + static_cast<float>(textureWidth) + horizontalHalo,
                     horizontalRect.top + static_cast<float>(horizontalHeight) + 1.0f);
  coreWindowUDF.roundOut();
  if (!coreWindowUDF.intersect(Rect::MakeWH(request.coreWidth, request.coreHeight))) {
    return nullptr;
  }
  auto coreSource = coreImage->makeSubset(coreWindowUDF);
  if (coreSource == nullptr) {
    return nullptr;
  }
  coreSource = coreSource->makeRasterized();
  if (coreSource == nullptr) {
    return nullptr;
  }
  // The window and textureRect are both integral in core-density space, so mapping the pass's local
  // coordinates onto the window is a plain integer translation: no fractional offset can differ
  // between windows.
  auto horizontalMatrix = Matrix::MakeTrans(textureRect.left - coreWindowUDF.left,
                                            horizontalRect.top - coreWindowUDF.top);
  FPArgs sourceArgs = FPArgs(context, 0, sourceDrawRect);
  auto horizontalSource =
      FragmentProcessor::Make(coreSource, sourceArgs, samplingArgs, &horizontalMatrix);
  auto horizontalProcessor = GlassUDFTentBlurFragmentProcessor::Make(
      allocator, std::move(horizontalSource), radius.x, GlassUDFBlurDirection::Horizontal,
      GlassUDFMaxTentRadius, false);
  if (horizontalProcessor == nullptr || !context->drawingManager()->fillRTWithFP(
                                            horizontalTarget, std::move(horizontalProcessor), 0)) {
    return nullptr;
  }
  auto verticalMatrix = Matrix::MakeTrans(0.0f, textureRect.top - horizontalRect.top);
  auto horizontalProxy = horizontalTarget->asTextureProxy();
  auto verticalSource =
      TiledTextureEffect::Make(allocator, horizontalProxy, samplingArgs, &verticalMatrix);
  auto verticalTarget = RenderTargetProxy::Make(context, textureWidth, textureHeight, false, 1,
                                                false, ImageOrigin::TopLeft, BackingFit::Exact);
  if (verticalTarget == nullptr) {
    return nullptr;
  }
  auto verticalProcessor = GlassUDFTentBlurFragmentProcessor::Make(
      allocator, std::move(verticalSource), radius.y, GlassUDFBlurDirection::Vertical,
      GlassUDFMaxTentRadius, true);
  if (verticalProcessor == nullptr ||
      !context->drawingManager()->fillRTWithFP(verticalTarget, std::move(verticalProcessor), 0)) {
    return nullptr;
  }
  return verticalTarget->asTextureProxy();
}

}  // namespace tgfx
