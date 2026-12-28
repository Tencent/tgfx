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
#include "core/images/ScaledImage.h"
#include "core/utils/Log.h"
#include "core/utils/UniqueID.h"
#include "gpu/DrawingManager.h"
#include "gpu/ProxyProvider.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "tgfx/core/BytesKey.h"
#include "tgfx/core/RenderFlags.h"

namespace tgfx {
std::shared_ptr<Image> RasterizedImage::Make(std::shared_ptr<Image> source, UniqueKey uniqueKey) {
  if (source == nullptr) {
    return nullptr;
  }
  auto image =
      std::make_shared<RasterizedImage>(MakeToken{}, std::move(source), std::move(uniqueKey));
  image->weakThis = image;
  return image;
}

RasterizedImage::RasterizedImage(MakeToken, std::shared_ptr<Image> source, UniqueKey uniqueKey)
    : uniqueKey(std::move(uniqueKey)), source(std::move(source)) {
}

std::shared_ptr<Image> RasterizedImage::makeRasterized() const {
  return weakThis.lock();
}

const UniqueKey& RasterizedImage::baseKey() const {
  // A wrapper can be created without ever being drawn. Resolve its picture dependencies only
  // when the texture key is requested, and keep the same private fallback for unsupported inputs.
  std::call_once(keyOnce, [this] {
    if (uniqueKey.empty()) {
      uniqueKey = source->getImageKey();
      if (uniqueKey.empty()) {
        uniqueKey = UniqueKey::Make();
      }
    }
  });
  return uniqueKey;
}

float RasterizedImage::getCacheScale(float drawScale) const {
  // If the source has mipmaps, cache the texture at the original scale to stay consistent with the
  // mipmap branch in getTextureKey().
  return source->hasMipmaps() ? 1.0f : source->getRasterizedScale(drawScale);
}

std::shared_ptr<TextureProxy> RasterizedImage::lockTextureProxy(const TPArgs& args) const {
  auto proxyProvider = args.context->proxyProvider();
  auto newScale = getCacheScale(args.drawScale);
  UniqueKey storage;
  const auto& textureKey = getTextureKeyForLookup(&storage, newScale);
  if (auto proxy = proxyProvider->findOrWrapTextureProxy(textureKey)) {
    return proxy;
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
  auto textureProxy = source->lockTextureProxy(newArgs);
  if (!textureProxy || textureKey.empty()) {
    return textureProxy;
  }
  proxyProvider->assignProxyUniqueKey(textureProxy, textureKey);
  if (!(args.renderFlags & RenderFlags::DisableCache)) {
    textureProxy->assignUniqueKey(textureKey);
  }
  return textureProxy;
}

PlacementPtr<FragmentProcessor> RasterizedImage::asFragmentProcessor(
    const FPArgs& args, const SamplingArgs& samplingArgs, const Matrix* uvMatrix) const {
  auto textureProxy = lockTextureProxy(
      TPArgs(args.context, args.renderFlags, hasMipmaps(), args.drawScale, BackingFit::Exact));
  if (textureProxy == nullptr) {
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
  if (newSource == nullptr) {
    return nullptr;
  }
  auto newType = newSource->type();
  if (newType == Type::Rasterized || newType == Type::Texture) {
    return newSource;
  }
  auto key = newSource->getImageKey();
  if (!key.empty()) {
    return Make(std::move(newSource), std::move(key));
  }
  // Pixel images get a private domain when wrapped. Native decoding and ScaledImage both
  // collapse successive resizes, so identify the actual input and final resize in that domain.
  // Appending every intermediate size would grow the key on every animation frame.
  auto scaled = newType == Type::Scaled ? static_cast<ScaledImage*>(newSource.get()) : nullptr;
  auto pixels = scaled ? scaled->source.get() : newSource.get();
  auto pixelType = pixels->type();
  if (pixelType != Type::Buffer && pixelType != Type::Codec && pixelType != Type::Generator &&
      pixelType != Type::Decoded) {
    return newSource->makeRasterized();
  }
  static const auto ScaleTag = UniqueID::Next();
  BytesKey fields(10);
  fields.write(ScaleTag);
  fields.write(static_cast<uint32_t>(pixelType));
  fields.write(pixels->width());
  fields.write(pixels->height());
  if (scaled && !scaled->writeTransformKey(&fields)) {
    return newSource->makeRasterized();
  }
  auto domain = baseKey().domainKey();
  key = UniqueKey::Append(domain, fields.data(), fields.size());
  if (key.empty()) {
    return newSource->makeRasterized();
  }
  return Make(std::move(newSource), std::move(key));
}

std::shared_ptr<Image> RasterizedImage::onPrepareDecoded(Context* context, DecodeMode mode) const {
  if (context != nullptr) {
    UniqueKey storage;
    const auto& key = getTextureKeyForLookup(&storage);
    if (context->proxyProvider()->findProxy(key) != nullptr ||
        context->resourceCache()->hasUniqueResource(key)) {
      return nullptr;
    }
  }
  auto newSource = source->onPrepareDecoded(context, mode);
  if (newSource == nullptr) {
    return nullptr;
  }
  DEBUG_ASSERT(newSource->width() == width() && newSource->height() == height());
  // Keep the prepared texture accessible through the original image's cache key.
  return Make(std::move(newSource), baseKey());
}

std::shared_ptr<Image> RasterizedImage::onMakeMipmapped(bool enabled) const {
  auto newSource = source->makeMipmapped(enabled);
  // A null newSource means the wrapped image cannot reach the requested mipmap state (texture
  // backed images reject mipmaps). Wrapping it anyway would hand back a non-null image whose source
  // is empty, and the next width()/height() dispatch dereferences null through the image vtable.
  if (newSource == nullptr) {
    return nullptr;
  }
  return Make(std::move(newSource), baseKey());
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
  return UniqueKey::Append(baseKey(), byteKey.data(), byteKey.size());
}

const UniqueKey& RasterizedImage::getTextureKeyForLookup(UniqueKey* storage,
                                                         float cacheScale) const {
  if (!hasMipmaps() && cacheScale >= 1.f) {
    return baseKey();
  }
  *storage = getTextureKey(cacheScale);
  return *storage;
}

}  // namespace tgfx
