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

#include "core/images/NoiseFilterImage.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include "core/images/RasterizedImage.h"
#include "core/utils/MathExtra.h"
#include "core/utils/Types.h"
#include "gpu/FilterEvaluationContext.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/TiledTextureEffect.h"

namespace tgfx {

namespace {

constexpr float WindowSamplingHalo = 1.0f;

bool SupportsWindowTileMode(TileMode mode) {
  return mode == TileMode::Clamp || mode == TileMode::Decal;
}

bool IsFiniteRect(const Rect& rect) {
  return std::isfinite(rect.left) && std::isfinite(rect.top) && std::isfinite(rect.right) &&
         std::isfinite(rect.bottom);
}

float NormalizeRasterScale(float scale) {
  if (!std::isfinite(scale) || scale <= 0.0f) {
    return 1.0f;
  }
  return std::min(scale, 1.0f);
}

void ReportWindowLimitError(FilterEvaluationContext* context, const char* label, int width,
                            int height, int maximumTextureDimension) {
  char message[192] = {};
  std::snprintf(message, sizeof(message),
                "NoiseFilterImage %s window %dx%d exceeds GPU texture limit %d.", label, width,
                height, maximumTextureDimension);
  ReportFilterError(context, message);
}

Rect ScaledWindowBounds(const Rect& windowRect, float scale) {
  auto scaledBounds = windowRect;
  if (scale < 1.0f) {
    scaledBounds.scale(scale, scale);
  }
  scaledBounds.roundOut();
  return scaledBounds;
}

PlacementPtr<FragmentProcessor> MakeWindowSampler(const FPArgs& args,
                                                  const std::shared_ptr<TextureProxy>& textureProxy,
                                                  const Rect& sourceRect, float scaleX,
                                                  float scaleY, const SamplingArgs& samplingArgs,
                                                  const Matrix* uvMatrix, bool alphaOnly) {
  if (textureProxy == nullptr || textureProxy->width() <= 0 || textureProxy->height() <= 0 ||
      sourceRect.isEmpty() || scaleX <= 0.0f || scaleY <= 0.0f) {
    return nullptr;
  }
  auto matrix = Matrix::MakeScale(scaleX, scaleY);
  matrix.preTranslate(-sourceRect.left, -sourceRect.top);
  if (uvMatrix != nullptr) {
    matrix.preConcat(*uvMatrix);
  }
  auto samplerArgs = samplingArgs;
  if (samplingArgs.sampleArea) {
    auto sampleArea = *samplingArgs.sampleArea;
    sampleArea.offset(-sourceRect.left, -sourceRect.top);
    sampleArea.scale(scaleX, scaleY);
    auto textureBounds = Rect::MakeWH(static_cast<float>(textureProxy->width()),
                                      static_cast<float>(textureProxy->height()));
    if (sampleArea.intersect(textureBounds)) {
      samplerArgs.sampleArea = sampleArea;
    } else {
      samplerArgs.sampleArea.reset();
    }
  }
  return TiledTextureEffect::Make(args.context->drawingAllocator(), textureProxy, samplerArgs,
                                  &matrix, alphaOnly);
}

}  // namespace

std::shared_ptr<NoiseFilterImage> NoiseFilterImage::Make(std::shared_ptr<FilterImage> filterImage,
                                                         OverlayCompositeSource compositeSource) {
  if (filterImage == nullptr) {
    return nullptr;
  }
  // Keep the exposed composite source tied to the image that is actually rendered, including
  // after decoded or mipmapped clones.
  compositeSource.source = filterImage->source;
  if (!compositeSource.isValid()) {
    return nullptr;
  }
  auto snapshot = filterImage->makeRasterized();
  if (snapshot == nullptr || Types::Get(snapshot.get()) != Types::ImageType::Rasterized) {
    return nullptr;
  }
  auto fullSnapshot = std::static_pointer_cast<RasterizedImage>(snapshot);
  auto image = std::shared_ptr<NoiseFilterImage>(
      new NoiseFilterImage(filterImage->source, filterImage->bounds, filterImage->filter,
                           std::move(compositeSource), std::move(fullSnapshot)));
  image->weakThis = image;
  return image;
}

NoiseFilterImage::NoiseFilterImage(std::shared_ptr<Image> source, const Rect& bounds,
                                   std::shared_ptr<ImageFilter> filter,
                                   OverlayCompositeSource compositeSource,
                                   std::shared_ptr<RasterizedImage> fullSnapshot)
    : FilterImage(std::move(source), bounds, std::move(filter)),
      compositeSource(std::move(compositeSource)), fullSnapshot(std::move(fullSnapshot)) {
}

std::shared_ptr<Image> NoiseFilterImage::makeRasterized() const {
  return fullSnapshot;
}

bool NoiseFilterImage::isWindowSamplingInvariant(const SamplingOptions& sampling) const {
  return !hasMipmaps() || sampling.mipmapMode == MipmapMode::None;
}

bool NoiseFilterImage::getOverlayCompositeSource(OverlayCompositeSource* source) const {
  if (source == nullptr || !compositeSource.isValid()) {
    return false;
  }
  *source = compositeSource;
  return true;
}

NoiseFilterImage::WindowPlan NoiseFilterImage::makeWindowPlan(const Rect& windowRect,
                                                              float rasterScale) const {
  WindowPlan plan = {};
  auto imageBounds = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
  if (windowRect.isEmpty() || !IsFiniteRect(windowRect) || !IsInteger(windowRect.left) ||
      !IsInteger(windowRect.top) || !IsInteger(windowRect.right) || !IsInteger(windowRect.bottom) ||
      !imageBounds.contains(windowRect)) {
    return plan;
  }
  auto scale = NormalizeRasterScale(rasterScale);
  if (scale >= 1.0f) {
    plan.sourceRect = windowRect;
    plan.width = static_cast<int>(windowRect.width());
    plan.height = static_cast<int>(windowRect.height());
    plan.scaleX = 1.0f;
    plan.scaleY = 1.0f;
    return plan;
  }
  auto fullBounds = ScaledWindowBounds(imageBounds, scale);
  auto fullWidth = static_cast<int>(fullBounds.width());
  auto fullHeight = static_cast<int>(fullBounds.height());
  if (fullWidth <= 0 || fullHeight <= 0) {
    return plan;
  }
  auto scaleX = static_cast<float>(static_cast<double>(fullWidth) / imageBounds.width());
  auto scaleY = static_cast<float>(static_cast<double>(fullHeight) / imageBounds.height());
  auto firstX =
      std::clamp(static_cast<int>(std::floor(static_cast<double>(windowRect.left) * scaleX)), 0,
                 fullWidth - 1);
  auto lastX =
      std::clamp(static_cast<int>(std::ceil(static_cast<double>(windowRect.right) * scaleX)),
                 firstX + 1, fullWidth);
  auto firstY =
      std::clamp(static_cast<int>(std::floor(static_cast<double>(windowRect.top) * scaleY)), 0,
                 fullHeight - 1);
  auto lastY =
      std::clamp(static_cast<int>(std::ceil(static_cast<double>(windowRect.bottom) * scaleY)),
                 firstY + 1, fullHeight);
  auto left =
      firstX == 0 ? imageBounds.left : static_cast<float>(static_cast<double>(firstX) / scaleX);
  auto right = lastX == fullWidth ? imageBounds.right
                                  : static_cast<float>(static_cast<double>(lastX) / scaleX);
  auto top =
      firstY == 0 ? imageBounds.top : static_cast<float>(static_cast<double>(firstY) / scaleY);
  auto bottom = lastY == fullHeight ? imageBounds.bottom
                                    : static_cast<float>(static_cast<double>(lastY) / scaleY);
  left = std::clamp(left, imageBounds.left, imageBounds.right);
  right = std::clamp(right, imageBounds.left, imageBounds.right);
  top = std::clamp(top, imageBounds.top, imageBounds.bottom);
  bottom = std::clamp(bottom, imageBounds.top, imageBounds.bottom);
  if (right <= left || bottom <= top) {
    return plan;
  }
  plan.sourceRect = Rect::MakeLTRB(left, top, right, bottom);
  plan.width = lastX - firstX;
  plan.height = lastY - firstY;
  plan.scaleX = scaleX;
  plan.scaleY = scaleY;
  return plan;
}

std::shared_ptr<TextureProxy> NoiseFilterImage::lockWindowTextureProxy(const WindowPlan& plan,
                                                                       const FPArgs& args) const {
  if (!plan.isValid() || args.context == nullptr || args.filterContext == nullptr) {
    return nullptr;
  }
  if (args.filterContext->hasError()) {
    return nullptr;
  }
  auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  if (plan.width > maximumTextureDimension || plan.height > maximumTextureDimension) {
    ReportWindowLimitError(args.filterContext, "output", plan.width, plan.height,
                           maximumTextureDimension);
    return nullptr;
  }

  FilterWindowKey::Spec spec = {};
  spec.producer = this;
  spec.source = source.get();
  spec.owner = this;
  spec.sourceRect = plan.sourceRect;
  spec.recordedRect = plan.sourceRect;
  spec.width = plan.width;
  spec.height = plan.height;
  spec.scale = NormalizeRasterScale(args.drawScale);
  spec.mipmapped = false;
  spec.renderFlags = args.renderFlags;
  spec.copyFilterMode = FilterMode::Nearest;
  spec.backingFit = BackingFit::Exact;
  auto key = FilterWindowKey::Make(spec);
  auto textureProxy = args.filterContext->findTexture(key);
  if (textureProxy != nullptr) {
    return textureProxy;
  }

  TPArgs tpArgs(args.context, args.renderFlags, false, std::max(plan.scaleX, plan.scaleY),
                BackingFit::Exact);
  tpArgs.filterContext = args.filterContext;
  if (plan.scaleX == 1.0f && plan.scaleY == 1.0f) {
    tpArgs.drawScale = 1.0f;
    textureProxy = lockTextureProxyForLocalBounds(plan.sourceRect, tpArgs);
  } else {
    textureProxy = lockTextureProxyForGrid(plan.sourceRect, plan.width, plan.height, plan.scaleX,
                                           plan.scaleY, tpArgs);
  }
  if (textureProxy == nullptr) {
    if (!args.filterContext->hasError()) {
      ReportFilterError(args.filterContext,
                        "Noise filter failed to materialize its bounded output window.");
    }
    return nullptr;
  }
  if (args.filterContext->hasError()) {
    return nullptr;
  }
  args.filterContext->addTexture(key, textureProxy);
  return textureProxy;
}

std::shared_ptr<TextureProxy> NoiseFilterImage::lockTextureProxyForWindow(
    const Rect& windowRect, const FPArgs& args) const {
  if (args.context == nullptr || args.filterContext == nullptr || windowRect.isEmpty()) {
    return nullptr;
  }
  if (args.filterContext->hasError()) {
    return nullptr;
  }
  auto imageBounds = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
  auto rasterScale = NormalizeRasterScale(args.drawScale);
  if (windowRect == imageBounds && args.materializationRect.isEmpty() && rasterScale == 1.0f) {
    auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
    if (width() > maximumTextureDimension || height() > maximumTextureDimension) {
      ReportWindowLimitError(args.filterContext, "full", width(), height(),
                             maximumTextureDimension);
      return nullptr;
    }
    TPArgs tpArgs(args.context, args.renderFlags, false, 1.0f, BackingFit::Exact);
    tpArgs.filterContext = args.filterContext;
    auto textureProxy = fullSnapshot->lockTextureProxy(tpArgs);
    if (textureProxy == nullptr && !args.filterContext->hasError()) {
      ReportFilterError(args.filterContext, "Noise filter failed to materialize its full texture.");
    }
    return textureProxy;
  }
  auto plan = makeWindowPlan(windowRect, rasterScale);
  if (!plan.isValid()) {
    return nullptr;
  }
  return lockWindowTextureProxy(plan, args);
}

std::shared_ptr<TextureProxy> NoiseFilterImage::lockTextureProxy(const TPArgs& args) const {
  if (args.context == nullptr) {
    return nullptr;
  }
  auto rasterScale = NormalizeRasterScale(args.drawScale);
  auto bounds = ScaledWindowBounds(
      Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height())), rasterScale);
  auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  auto rasterWidth = static_cast<int>(bounds.width());
  auto rasterHeight = static_cast<int>(bounds.height());
  if (rasterWidth > maximumTextureDimension || rasterHeight > maximumTextureDimension) {
    ReportWindowLimitError(args.filterContext, "full", rasterWidth, rasterHeight,
                           maximumTextureDimension);
    return nullptr;
  }
  auto tpArgs = args;
  tpArgs.drawScale = rasterScale;
  tpArgs.backingFit = BackingFit::Exact;
  auto textureProxy = FilterImage::lockTextureProxy(tpArgs);
  if (textureProxy == nullptr) {
    ReportFilterError(args.filterContext, "Noise filter failed to materialize its full texture.");
  }
  return textureProxy;
}

bool NoiseFilterImage::canUseWindow(const FPArgs& args, const SamplingArgs& samplingArgs,
                                    const Matrix* uvMatrix) const {
  if (args.context == nullptr || args.filterContext == nullptr || args.drawRect.isEmpty()) {
    return false;
  }
  if (uvMatrix != nullptr && uvMatrix->hasPerspective()) {
    return false;
  }
  if (!SupportsWindowTileMode(samplingArgs.tileModeX) ||
      !SupportsWindowTileMode(samplingArgs.tileModeY)) {
    return false;
  }
  if (samplingArgs.sampleArea.has_value() &&
      (samplingArgs.sampleArea->isEmpty() || !IsFiniteRect(*samplingArgs.sampleArea))) {
    return false;
  }
  return true;
}

PlacementPtr<FragmentProcessor> NoiseFilterImage::makeFullProcessor(
    const FPArgs& args, const SamplingArgs& samplingArgs, const Matrix* uvMatrix) const {
  if (args.context == nullptr) {
    return nullptr;
  }
  auto rasterScale = NormalizeRasterScale(args.drawScale);
  auto imageBounds = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
  auto requiresMipmaps = hasMipmaps() && samplingArgs.sampling.mipmapMode != MipmapMode::None;
  if (rasterScale < 1.0f && !requiresMipmaps) {
    FilterEvaluationContext localContext = {};
    auto fullArgs = args;
    auto context = args.filterContext != nullptr ? args.filterContext : &localContext;
    fullArgs.filterContext = context;
    auto plan = makeWindowPlan(imageBounds, rasterScale);
    if (!plan.isValid()) {
      ReportFilterError(context, "Noise filter cannot represent its scaled full window.");
      return nullptr;
    }
    auto textureProxy = lockWindowTextureProxy(plan, fullArgs);
    if (textureProxy == nullptr) {
      if (!context->hasError()) {
        ReportFilterError(context, "Noise filter failed to create its scaled full texture.");
      }
      return nullptr;
    }
    auto result = MakeWindowSampler(args, textureProxy, plan.sourceRect, plan.scaleX, plan.scaleY,
                                    samplingArgs, uvMatrix, isAlphaOnly());
    if (result == nullptr && !context->hasError()) {
      ReportFilterError(context, "Noise filter failed to sample its scaled full texture.");
    }
    return result;
  }
  auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  if (width() > maximumTextureDimension || height() > maximumTextureDimension) {
    ReportWindowLimitError(args.filterContext, "full", width(), height(), maximumTextureDimension);
    return nullptr;
  }
  auto result = fullSnapshot->asFragmentProcessor(args, samplingArgs, uvMatrix);
  if (result == nullptr && args.filterContext != nullptr && !args.filterContext->hasError()) {
    ReportFilterError(args.filterContext,
                      "Noise filter failed to create its full raster processor.");
  }
  return result;
}

PlacementPtr<FragmentProcessor> NoiseFilterImage::asFragmentProcessor(
    const FPArgs& args, const SamplingArgs& samplingArgs, const Matrix* uvMatrix) const {
  if (args.filterContext != nullptr && args.filterContext->hasError()) {
    return nullptr;
  }
  if ((hasMipmaps() && samplingArgs.sampling.mipmapMode != MipmapMode::None) ||
      !canUseWindow(args, samplingArgs, uvMatrix)) {
    return makeFullProcessor(args, samplingArgs, uvMatrix);
  }
  auto tileRect = args.drawRect;
  if (uvMatrix != nullptr) {
    tileRect = uvMatrix->mapRect(tileRect);
  }
  if (tileRect.isEmpty() || !IsFiniteRect(tileRect)) {
    if (tileRect.isEmpty()) {
      return makeFullProcessor(args, samplingArgs, uvMatrix);
    }
    ReportFilterError(args.filterContext, "Noise filter window mapping is not finite.");
    return nullptr;
  }
  if (samplingArgs.sampleArea && !tileRect.intersect(*samplingArgs.sampleArea)) {
    if (samplingArgs.tileModeX == TileMode::Decal && samplingArgs.tileModeY == TileMode::Decal) {
      return nullptr;
    }
    return makeFullProcessor(args, samplingArgs, uvMatrix);
  }
  auto imageBounds = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
  auto visibleExpandedRect = tileRect;
  visibleExpandedRect.outset(WindowSamplingHalo, WindowSamplingHalo);
  if (!visibleExpandedRect.intersect(imageBounds)) {
    if (samplingArgs.tileModeX == TileMode::Decal && samplingArgs.tileModeY == TileMode::Decal) {
      return nullptr;
    }
    return makeFullProcessor(args, samplingArgs, uvMatrix);
  }
  auto mappedRect = tileRect;
  if (!args.materializationRect.isEmpty()) {
    mappedRect = args.materializationRect;
    if (uvMatrix != nullptr) {
      mappedRect = uvMatrix->mapRect(mappedRect);
    }
    if (!IsFiniteRect(mappedRect) || mappedRect.isEmpty()) {
      args.filterContext->markFallback();
      mappedRect = tileRect;
    } else if (samplingArgs.sampleArea && !mappedRect.intersect(*samplingArgs.sampleArea)) {
      args.filterContext->markFallback();
      mappedRect = tileRect;
    }
  }
  auto expandedRect = mappedRect;
  expandedRect.outset(WindowSamplingHalo, WindowSamplingHalo);
  if (expandedRect.isEmpty() || !IsFiniteRect(expandedRect)) {
    ReportFilterError(args.filterContext, "Noise filter sampling window is not finite.");
    return nullptr;
  }
  if (!expandedRect.intersect(imageBounds)) {
    if (!args.materializationRect.isEmpty()) {
      args.filterContext->markFallback();
    }
    mappedRect = tileRect;
    expandedRect = mappedRect;
    expandedRect.outset(WindowSamplingHalo, WindowSamplingHalo);
    // tileRect with the same halo already intersected imageBounds above.
    expandedRect.intersect(imageBounds);
  }
  auto leftIndex = std::floor(static_cast<double>(expandedRect.left));
  auto topIndex = std::floor(static_cast<double>(expandedRect.top));
  auto rightIndex = std::ceil(static_cast<double>(expandedRect.right));
  auto bottomIndex = std::ceil(static_cast<double>(expandedRect.bottom));
  auto left = static_cast<int>(std::clamp(leftIndex, 0.0, static_cast<double>(width())));
  auto top = static_cast<int>(std::clamp(topIndex, 0.0, static_cast<double>(height())));
  auto right = static_cast<int>(std::clamp(rightIndex, 0.0, static_cast<double>(width())));
  auto bottom = static_cast<int>(std::clamp(bottomIndex, 0.0, static_cast<double>(height())));
  if (left >= right || top >= bottom) {
    return makeFullProcessor(args, samplingArgs, uvMatrix);
  }
  auto windowRect = Rect::MakeLTRB(static_cast<float>(left), static_cast<float>(top),
                                   static_cast<float>(right), static_cast<float>(bottom));
  auto rasterScale = NormalizeRasterScale(args.drawScale);
  if (windowRect == imageBounds && args.materializationRect.isEmpty() &&
      samplingArgs.sampleArea == std::nullopt && rasterScale == 1.0f) {
    return makeFullProcessor(args, samplingArgs, uvMatrix);
  }

  auto plan = makeWindowPlan(windowRect, rasterScale);
  if (!plan.isValid()) {
    return makeFullProcessor(args, samplingArgs, uvMatrix);
  }
  auto textureProxy = lockWindowTextureProxy(plan, args);
  if (textureProxy == nullptr) {
    if (!args.filterContext->hasError()) {
      ReportFilterError(args.filterContext,
                        "Noise filter failed to materialize its bounded output window.");
    }
    return nullptr;
  }

  auto result = MakeWindowSampler(args, textureProxy, plan.sourceRect, plan.scaleX, plan.scaleY,
                                  samplingArgs, uvMatrix, isAlphaOnly());
  if (result == nullptr) {
    ReportFilterError(args.filterContext,
                      "Noise filter failed to sample its bounded output window.");
  }
  return result;
}

std::shared_ptr<Image> NoiseFilterImage::onMakeSubset(const Rect& subset) const {
  // Preserve the deferred window path and its producer identity when a caller draws a subset.
  return Image::onMakeSubset(subset);
}

std::shared_ptr<Image> NoiseFilterImage::onMakeWithFilter(std::shared_ptr<ImageFilter> filter,
                                                          Point* offset,
                                                          const Rect* clipRect) const {
  return Image::onMakeWithFilter(std::move(filter), offset, clipRect);
}

std::shared_ptr<Image> NoiseFilterImage::onMakeScaled(int newWidth, int newHeight,
                                                      const SamplingOptions& sampling) const {
  auto plain = FilterImage::Wrap(source, bounds, filter);
  if (plain == nullptr) {
    return nullptr;
  }
  auto scaled = plain->makeScaled(newWidth, newHeight, sampling);
  return scaled == nullptr ? nullptr : scaled->makeRasterized();
}

std::shared_ptr<Image> NoiseFilterImage::onMakeDecoded(Context* context, bool tryHardware) const {
  auto decoded = TransformImage::onMakeDecoded(context, tryHardware);
  if (decoded == nullptr || decoded == weakThis.lock()) {
    return nullptr;
  }
  if (Types::Get(decoded.get()) != Types::ImageType::Filter) {
    return nullptr;
  }
  auto decodedFilter = std::static_pointer_cast<FilterImage>(decoded);
  return Make(std::move(decodedFilter), compositeSource);
}

std::shared_ptr<Image> NoiseFilterImage::onMakeMipmapped(bool enabled) const {
  auto newFilter = TransformImage::onMakeMipmapped(enabled);
  if (newFilter == nullptr) {
    return nullptr;
  }
  if (newFilter == weakThis.lock()) {
    return weakThis.lock();
  }
  if (Types::Get(newFilter.get()) != Types::ImageType::Filter) {
    return nullptr;
  }
  auto filter = std::static_pointer_cast<FilterImage>(newFilter);
  return Make(std::move(filter), compositeSource);
}

}  // namespace tgfx
