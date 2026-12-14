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

#include "RasterizedImage.h"
#include <algorithm>
#include <cmath>
#include "core/images/FilterEvaluationContext.h"
#include "core/utils/Log.h"
#include "gpu/DrawingManager.h"
#include "gpu/ProxyProvider.h"
#include "gpu/RasterizationUtils.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "tgfx/core/RenderFlags.h"

namespace tgfx {

namespace {

struct DeferredWindowProcessorFactory {
  std::shared_ptr<Image> source = nullptr;
  FilterEvaluationContext* filterContext = nullptr;

  PlacementPtr<FragmentProcessor> operator()(const FPArgs& args, const Matrix& sourceMatrix, float,
                                             float) const {
    auto childArgs = args;
    childArgs.filterContext = filterContext;
    return FragmentProcessor::Make(source, childArgs, SamplingOptions(), SrcRectConstraint::Fast,
                                   &sourceMatrix);
  }
};

bool SupportsWindowTileMode(TileMode mode) {
  return mode == TileMode::Clamp || mode == TileMode::Decal;
}

bool SupportsWindowedSampling(const SamplingArgs& samplingArgs) {
  return SupportsWindowTileMode(samplingArgs.tileModeX) &&
         SupportsWindowTileMode(samplingArgs.tileModeY);
}

PlacementPtr<FragmentProcessor> MakeWindowSampler(BlockAllocator* allocator,
                                                  const std::shared_ptr<TextureProxy>& textureProxy,
                                                  const Rect& windowBounds,
                                                  const SamplingArgs& samplingArgs,
                                                  const Matrix* uvMatrix, bool alphaOnly) {
  auto sampling = samplingArgs;
  auto matrix = Matrix::MakeTrans(-windowBounds.left, -windowBounds.top);
  matrix.postScale(static_cast<float>(textureProxy->width()) / windowBounds.width(),
                   static_cast<float>(textureProxy->height()) / windowBounds.height());
  if (sampling.sampleArea) {
    auto sampleArea = *sampling.sampleArea;
    matrix.mapRect(&sampleArea);
    sampling.sampleArea = sampleArea;
  }
  if (uvMatrix) {
    matrix.preConcat(*uvMatrix);
  }
  return TiledTextureEffect::Make(allocator, textureProxy, sampling, &matrix, alphaOnly);
}

}  // namespace

RasterizedImage::RasterizedImage(UniqueKey uniqueKey, std::shared_ptr<Image> source,
                                 bool deferToFilterContext)
    : uniqueKey(std::move(uniqueKey)), source(std::move(source)),
      deferToFilterContext(deferToFilterContext) {
}

std::shared_ptr<RasterizedImage> RasterizedImage::MakeDeferred(std::shared_ptr<Image> source) {
  if (source == nullptr) {
    return nullptr;
  }
  auto image = std::make_shared<RasterizedImage>(UniqueKey::Make(), std::move(source), true);
  image->weakThis = image;
  return image;
}

std::shared_ptr<Image> RasterizedImage::makeRasterized() const {
  return weakThis.lock();
}

PlacementPtr<FragmentProcessor> RasterizedImage::asDirectFragmentProcessor(
    const FPArgs& args, const SamplingArgs& samplingArgs, const Matrix* uvMatrix) const {
  if (!canEvaluateDirectly() || args.context == nullptr) {
    return nullptr;
  }
  return FragmentProcessor::Make(source, args, samplingArgs, uvMatrix);
}

float RasterizedImage::getCacheScale(float drawScale) const {
  // If the source has mipmaps, cache the texture at the original scale to stay consistent with the
  // mipmap branch in getTextureKey().
  return source->hasMipmaps() ? 1.0f : source->getRasterizedScale(drawScale);
}

std::shared_ptr<TextureProxy> RasterizedImage::lockTextureProxy(const TPArgs& args) const {
  auto proxyProvider = args.context->proxyProvider();
  auto newScale = getCacheScale(args.drawScale);
  auto textureKey = getTextureKey(newScale);
  auto textureProxy = proxyProvider->findOrWrapTextureProxy(textureKey);
  if (textureProxy != nullptr) {
    return textureProxy;
  }
  auto newArgs = args;
  newArgs.backingFit = BackingFit::Exact;
  newArgs.drawScale = newScale;
  if (hasMipmaps()) {
    // The cache key carries a MipmapFlag whenever the source has mipmaps, so upgrade the proxy
    // request to match. Otherwise a later mipmapped draw could reuse a non-mipmapped proxy cached
    // under the same key.
    newArgs.mipmapped = true;
  }
  textureProxy = source->lockTextureProxy(newArgs);
  if (textureProxy == nullptr) {
    return nullptr;
  }
  proxyProvider->assignProxyUniqueKey(textureProxy, textureKey);
  if (!(args.renderFlags & RenderFlags::DisableCache)) {
    textureProxy->assignUniqueKey(textureKey);
  }
  return textureProxy;
}

PlacementPtr<FragmentProcessor> RasterizedImage::asFragmentProcessor(
    const FPArgs& args, const SamplingArgs& samplingArgs, const Matrix* uvMatrix) const {
  auto filterContext = args.filterContext;
  if (deferToFilterContext && filterContext != nullptr && args.context != nullptr &&
      !hasMipmaps() && SupportsWindowedSampling(samplingArgs)) {
    if (filterContext->hasError()) {
      return nullptr;
    }
    if (args.drawRect.isEmpty()) {
      return nullptr;
    }
    auto drawBounds = args.drawRect;
    if (uvMatrix) {
      drawBounds = uvMatrix->mapRect(drawBounds);
    }
    auto sourceBounds = Rect::MakeWH(static_cast<float>(width()), static_cast<float>(height()));
    if (!drawBounds.intersect(sourceBounds)) {
      return nullptr;
    }
    auto cacheScale = getCacheScale(args.drawScale);
    if (!std::isfinite(cacheScale) || cacheScale <= 0.0f) {
      filterContext->reportError("Filter evaluation cannot represent the source raster scale.");
      return nullptr;
    }
    auto isNearest = samplingArgs.sampling.magFilterMode == FilterMode::Nearest &&
                     samplingArgs.sampling.minFilterMode == FilterMode::Nearest;
    if (!isNearest) {
      // A linear read can need one texel beyond the visible window.
      drawBounds.outset(1.0f / cacheScale, 1.0f / cacheScale);
    }
    if (!drawBounds.intersect(sourceBounds)) {
      return nullptr;
    }
    drawBounds.roundOut();

    auto scaledBounds = drawBounds;
    auto adjustedScale = std::min(cacheScale, 1.0f);
    scaledBounds.scale(adjustedScale, adjustedScale);
    scaledBounds.roundOut();
    auto textureWidth = static_cast<int>(scaledBounds.width());
    auto textureHeight = static_cast<int>(scaledBounds.height());
    auto maximumTextureDimension = args.context->gpu()->limits()->maxTextureDimension2D;
    if (textureWidth <= 0 || textureHeight <= 0) {
      return nullptr;
    }
    if (textureWidth > maximumTextureDimension || textureHeight > maximumTextureDimension) {
      filterContext->reportError(
          "Filter evaluation source window exceeds the GPU texture dimension limit.");
      return nullptr;
    }

    FilterWindowKey key = {};
    key.producer = this;
    key.sourceRect = drawBounds;
    key.recordedRect = drawBounds;
    key.width = textureWidth;
    key.height = textureHeight;
    key.scale = cacheScale;
    // Noise references its input from more than one branch; materialize each request window once.
    auto textureProxy = filterContext->findTexture(key);
    if (textureProxy == nullptr) {
      TPArgs tpArgs(args.context, args.renderFlags, false, cacheScale, BackingFit::Exact);
      DeferredWindowProcessorFactory factory = {source, filterContext};
      textureProxy = RasterizeFragmentProcessor(tpArgs, drawBounds, isAlphaOnly(), factory);
      if (textureProxy == nullptr || filterContext->hasError()) {
        filterContext->reportError("Filter evaluation failed to materialize a source window.");
        return nullptr;
      }
      filterContext->addTexture(key, textureProxy);
    }
    return MakeWindowSampler(args.context->drawingAllocator(), textureProxy, drawBounds,
                             samplingArgs, uvMatrix, isAlphaOnly());
  }

  auto textureProxy = lockTextureProxy(
      TPArgs(args.context, args.renderFlags, hasMipmaps(), args.drawScale, BackingFit::Exact));
  if (textureProxy == nullptr) {
    if (filterContext != nullptr) {
      filterContext->reportError("Filter evaluation failed to create a full raster fallback.");
    }
    return nullptr;
  }
  // Derive the content size from the source instead of the proxy. A cached texture view can be
  // larger than the content it carries, for example a hardware-decoded video buffer aligned by the
  // decoder, and the proxy reports that padded size once it is rewrapped from the resource cache.
  // Using the source size keeps the coordinate transform and the sampling clamp identical whether
  // the proxy was freshly created or rewrapped, so the padding is never sampled. When the source
  // reports no size (for example a provider that serves a lower-density variant whose texture does
  // not match the logical size), fall back to the proxy size so the transform matches the texture
  // that lockTextureProxy() actually produced.
  auto contentSize = source->getRasterizedSize(getCacheScale(args.drawScale));
  if (contentSize.isEmpty()) {
    contentSize = ISize::Make(textureProxy->width(), textureProxy->height());
  }
  auto fpMatrix =
      Matrix::MakeScale(static_cast<float>(contentSize.width) / static_cast<float>(width()),
                        static_cast<float>(contentSize.height) / static_cast<float>(height()));
  SamplingArgs newSamplingArgs = samplingArgs;
  if (samplingArgs.sampleArea) {
    Rect subset = *samplingArgs.sampleArea;
    fpMatrix.mapRect(&subset);
    newSamplingArgs.sampleArea = subset;
  } else {
    newSamplingArgs.sampleArea =
        Rect::MakeWH(static_cast<float>(contentSize.width), static_cast<float>(contentSize.height));
  }
  if (uvMatrix) {
    fpMatrix.preConcat(*uvMatrix);
  }
  auto allocator = args.context->drawingAllocator();
  return TiledTextureEffect::Make(allocator, std::move(textureProxy), newSamplingArgs, &fpMatrix,
                                  isAlphaOnly());
}

std::shared_ptr<Image> RasterizedImage::onMakeScaled(int newWidth, int newHeight,
                                                     const SamplingOptions& sampling) const {
  auto newSource = source->makeScaled(newWidth, newHeight, sampling);
  if (deferToFilterContext) {
    return MakeDeferred(std::move(newSource));
  }
  return newSource->makeRasterized();
}

std::shared_ptr<Image> RasterizedImage::onMakeDecoded(Context* context, bool tryHardware) const {
  auto key = getTextureKey();
  if (context != nullptr) {
    auto proxy = context->proxyProvider()->findProxy(key);
    if (proxy != nullptr) {
      return nullptr;
    }
    if (context->resourceCache()->hasUniqueResource(key)) {
      return nullptr;
    }
  }
  auto newSource = source->onMakeDecoded(context, tryHardware);
  if (newSource == nullptr) {
    return nullptr;
  }
  DEBUG_ASSERT(newSource->width() == width() && newSource->height() == height());
  // Keep the prepared texture accessible through the original image's cache key.
  auto image =
      std::make_shared<RasterizedImage>(uniqueKey, std::move(newSource), deferToFilterContext);
  image->weakThis = image;
  return image;
}

std::shared_ptr<Image> RasterizedImage::onMakeMipmapped(bool enabled) const {
  auto newSource = source->makeMipmapped(enabled);
  // A null newSource means the wrapped image cannot reach the requested mipmap state (texture
  // backed images reject mipmaps). Wrapping it anyway would hand back a non-null image whose source
  // is empty, and the next width()/height() dispatch dereferences null through the image vtable.
  if (newSource == nullptr) {
    return nullptr;
  }
  auto image =
      std::make_shared<RasterizedImage>(uniqueKey, std::move(newSource), deferToFilterContext);
  image->weakThis = image;
  return image;
}

UniqueKey RasterizedImage::getTextureKey(float cacheScale) const {
  BytesKey byteKey = {};
  if (hasMipmaps()) {
    static const auto MipmapFlag = UniqueID::Next();
    byteKey.write(MipmapFlag);
  }
  if (cacheScale < 1.f) {
    byteKey.write(cacheScale);
  }
  return UniqueKey::Append(uniqueKey, byteKey.data(), byteKey.size());
}

}  // namespace tgfx
