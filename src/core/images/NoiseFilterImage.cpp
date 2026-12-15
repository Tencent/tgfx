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
#include "core/images/FilterImage.h"
#include "core/utils/MathExtra.h"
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

void ReportWindowLimitError(FilterEvaluationContext* context, int width, int height,
                            int maximumTextureDimension) {
  char message[192] = {};
  std::snprintf(message, sizeof(message),
                "NoiseFilterImage output window %dx%d exceeds GPU texture limit %d.", width, height,
                maximumTextureDimension);
  ReportFilterError(context, message);
}

}  // namespace

std::shared_ptr<NoiseFilterImage> NoiseFilterImage::Make(std::shared_ptr<FilterImage> filterImage,
                                                         std::shared_ptr<Shader> noiseOverlayShader,
                                                         BlendMode blendMode) {
  if (filterImage == nullptr) {
    return nullptr;
  }
  auto image = std::shared_ptr<NoiseFilterImage>(
      new NoiseFilterImage(std::move(filterImage), std::move(noiseOverlayShader), blendMode));
  image->weakThis = image;
  return image;
}

NoiseFilterImage::NoiseFilterImage(std::shared_ptr<FilterImage> filterImage,
                                   std::shared_ptr<Shader> noiseOverlayShader, BlendMode blendMode)
    : RasterizedImage(UniqueKey::Make(), filterImage), filterImage(std::move(filterImage)),
      noiseOverlayShader(std::move(noiseOverlayShader)), blendMode(blendMode) {
}

std::shared_ptr<Image> NoiseFilterImage::makeRasterized() const {
  return filterImage->makeRasterized();
}

bool NoiseFilterImage::getNoiseCompositeSource(NoiseCompositeSource* source) const {
  if (source == nullptr || filterImage == nullptr || filterImage->source == nullptr ||
      noiseOverlayShader == nullptr || !FloatNearlyEqual(filterImage->bounds.x(), 0.0f) ||
      !FloatNearlyEqual(filterImage->bounds.y(), 0.0f)) {
    return false;
  }
  source->source = filterImage->source;
  source->noiseOverlayShader = noiseOverlayShader;
  source->blendMode = blendMode;
  return true;
}

std::shared_ptr<TextureProxy> NoiseFilterImage::LockWindowTextureProxy(const Rect& windowRect,
                                                                       const FPArgs& args) const {
  if (args.context == nullptr || args.filterContext == nullptr || filterImage == nullptr ||
      windowRect.isEmpty() || hasMipmaps()) {
    return nullptr;
  }
  auto imageBounds = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
  if (!IsFiniteRect(windowRect) || !IsInteger(windowRect.left) || !IsInteger(windowRect.top) ||
      !IsInteger(windowRect.right) || !IsInteger(windowRect.bottom) ||
      !imageBounds.contains(windowRect)) {
    return nullptr;
  }
  auto textureWidth = static_cast<int>(windowRect.width());
  auto textureHeight = static_cast<int>(windowRect.height());
  if (textureWidth <= 0 || textureHeight <= 0) {
    return nullptr;
  }
  if (args.filterContext->hasError()) {
    return nullptr;
  }
  auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  if (textureWidth > maximumTextureDimension || textureHeight > maximumTextureDimension) {
    ReportWindowLimitError(args.filterContext, textureWidth, textureHeight,
                           maximumTextureDimension);
    return nullptr;
  }

  FilterWindowKey key = {};
  key.producer = this;
  key.source = filterImage.get();
  key.sourceRect = windowRect;
  key.recordedRect = windowRect;
  key.width = textureWidth;
  key.height = textureHeight;
  key.scale = 1.0f;
  key.mipmapped = false;
  key.alphaOnly = isAlphaOnly();
  key.colorSpace = colorSpace().get();
  key.renderFlags = args.renderFlags;
  key.copyFilterMode = FilterMode::Nearest;
  auto textureProxy = args.filterContext->findTexture(key);
  if (textureProxy != nullptr) {
    return textureProxy;
  }

  TPArgs tpArgs(args.context, args.renderFlags, false, 1.0f, BackingFit::Exact);
  tpArgs.filterContext = args.filterContext;
  textureProxy = filterImage->lockTextureProxyForLocalBounds(windowRect, tpArgs);
  if (textureProxy == nullptr) {
    if (!args.filterContext->hasError()) {
      ReportFilterError(args.filterContext,
                        "Noise filter failed to materialize its bounded output window.");
    }
    return nullptr;
  }
  args.filterContext->addTexture(key, textureProxy);
  if (args.filterContext->hasError()) {
    return nullptr;
  }
  return textureProxy;
}

std::shared_ptr<TextureProxy> NoiseFilterImage::lockTextureProxyForWindow(
    const Rect& windowRect, const FPArgs& args) const {
  if (args.context == nullptr || args.filterContext == nullptr || filterImage == nullptr ||
      windowRect.isEmpty() || hasMipmaps()) {
    return nullptr;
  }
  if (args.filterContext->hasError()) {
    return nullptr;
  }
  auto imageBounds = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
  if (windowRect == imageBounds && args.materializationRect.isEmpty()) {
    auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
    if (width() > maximumTextureDimension || height() > maximumTextureDimension) {
      ReportWindowLimitError(args.filterContext, width(), height(), maximumTextureDimension);
      return nullptr;
    }
    TPArgs tpArgs(args.context, args.renderFlags, false, 1.0f, BackingFit::Exact);
    tpArgs.filterContext = args.filterContext;
    auto textureProxy = RasterizedImage::lockTextureProxy(tpArgs);
    if (textureProxy == nullptr && !args.filterContext->hasError()) {
      ReportFilterError(args.filterContext, "Noise filter failed to materialize its full texture.");
    }
    return textureProxy;
  }
  return LockWindowTextureProxy(windowRect, args);
}

bool NoiseFilterImage::CanUseWindow(const FPArgs& args, const SamplingArgs& samplingArgs,
                                    const Matrix* uvMatrix) const {
  if (args.context == nullptr || args.filterContext == nullptr || args.drawRect.isEmpty() ||
      filterImage == nullptr || hasMipmaps()) {
    return false;
  }
  if (uvMatrix != nullptr && uvMatrix->hasPerspective()) {
    return false;
  }
  if (!SupportsWindowTileMode(samplingArgs.tileModeX) ||
      !SupportsWindowTileMode(samplingArgs.tileModeY) ||
      samplingArgs.constraint == SrcRectConstraint::Strict) {
    return false;
  }
  auto fullImageRect = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
  if (samplingArgs.sampleArea.has_value() && *samplingArgs.sampleArea != fullImageRect) {
    return false;
  }
  return true;
}

PlacementPtr<FragmentProcessor> NoiseFilterImage::MakeFullProcessor(
    const FPArgs& args, const SamplingArgs& samplingArgs, const Matrix* uvMatrix) const {
  if (args.filterContext != nullptr && args.context != nullptr) {
    auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
    if (width() > maximumTextureDimension || height() > maximumTextureDimension) {
      ReportWindowLimitError(args.filterContext, width(), height(), maximumTextureDimension);
      return nullptr;
    }
  }
  auto result = RasterizedImage::asFragmentProcessor(args, samplingArgs, uvMatrix);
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
  if (!CanUseWindow(args, samplingArgs, uvMatrix)) {
    return MakeFullProcessor(args, samplingArgs, uvMatrix);
  }
  auto tileRect = args.drawRect;
  if (uvMatrix != nullptr) {
    tileRect = uvMatrix->mapRect(tileRect);
  }
  if (tileRect.isEmpty() || !IsFiniteRect(tileRect)) {
    if (tileRect.isEmpty()) {
      return MakeFullProcessor(args, samplingArgs, uvMatrix);
    }
    ReportFilterError(args.filterContext, "Noise filter window mapping is not finite.");
    return nullptr;
  }
  auto imageBounds = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
  auto visibleExpandedRect = tileRect;
  visibleExpandedRect.outset(WindowSamplingHalo, WindowSamplingHalo);
  if (!visibleExpandedRect.intersect(imageBounds)) {
    if (samplingArgs.tileModeX == TileMode::Decal && samplingArgs.tileModeY == TileMode::Decal) {
      return nullptr;
    }
    return MakeFullProcessor(args, samplingArgs, uvMatrix);
  }
  auto mappedRect = tileRect;
  if (!args.materializationRect.isEmpty()) {
    mappedRect = args.materializationRect;
    if (uvMatrix != nullptr) {
      mappedRect = uvMatrix->mapRect(mappedRect);
    }
  }
  if (mappedRect.isEmpty() || !IsFiniteRect(mappedRect)) {
    mappedRect = tileRect;
  }
  auto expandedRect = mappedRect;
  expandedRect.outset(WindowSamplingHalo, WindowSamplingHalo);
  if (expandedRect.isEmpty() || !IsFiniteRect(expandedRect)) {
    ReportFilterError(args.filterContext, "Noise filter sampling window is not finite.");
    return nullptr;
  }
  if (!expandedRect.intersect(imageBounds)) {
    if (!args.materializationRect.isEmpty() && args.filterContext != nullptr) {
      args.filterContext->markFallback();
    }
    mappedRect = tileRect;
    expandedRect = mappedRect;
    expandedRect.outset(WindowSamplingHalo, WindowSamplingHalo);
    if (!expandedRect.intersect(imageBounds)) {
      if (samplingArgs.tileModeX == TileMode::Decal && samplingArgs.tileModeY == TileMode::Decal) {
        return nullptr;
      }
      return MakeFullProcessor(args, samplingArgs, uvMatrix);
    }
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
    return MakeFullProcessor(args, samplingArgs, uvMatrix);
  }
  auto windowRect = Rect::MakeLTRB(static_cast<float>(left), static_cast<float>(top),
                                   static_cast<float>(right), static_cast<float>(bottom));
  if (windowRect == imageBounds && args.materializationRect.isEmpty()) {
    return MakeFullProcessor(args, samplingArgs, uvMatrix);
  }

  auto textureProxy = LockWindowTextureProxy(windowRect, args);
  if (textureProxy == nullptr) {
    if (!args.filterContext->hasError()) {
      ReportFilterError(args.filterContext,
                        "Noise filter failed to materialize its bounded output window.");
    }
    return nullptr;
  }

  auto samplerArgs = samplingArgs;
  samplerArgs.sampleArea = Rect::MakeWH(windowRect.width(), windowRect.height());
  auto matrix = Matrix::MakeTrans(-windowRect.left, -windowRect.top);
  if (uvMatrix != nullptr) {
    matrix.preConcat(*uvMatrix);
  }
  auto result = TiledTextureEffect::Make(args.context->drawingAllocator(), textureProxy,
                                         samplerArgs, &matrix, isAlphaOnly());
  if (result == nullptr) {
    ReportFilterError(args.filterContext,
                      "Noise filter failed to sample its bounded output window.");
  }
  return result;
}

}  // namespace tgfx
