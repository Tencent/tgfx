/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#pragma once

#include <mutex>
#include "core/images/PixelImage.h"
#include "gpu/resources/ResourceKey.h"

namespace tgfx {
/**
 * RasterizedImage is an image that rasterizes another image and stores the result as a GPU texture
 * for repeated rendering.
 */
class RasterizedImage : public Image {
  // Keep make_shared while requiring callers to go through Make() to initialize weakThis.
  struct MakeToken {
    explicit MakeToken() = default;
  };

 public:
  static std::shared_ptr<Image> Make(std::shared_ptr<Image> source, UniqueKey uniqueKey = {});

  RasterizedImage(MakeToken, std::shared_ptr<Image> source, UniqueKey uniqueKey);

  int width() const override {
    return source->width();
  }

  int height() const override {
    return source->height();
  }

  bool isAlphaOnly() const override {
    return source->isAlphaOnly();
  }

  bool isFullyDecoded() const override {
    return source->isFullyDecoded();
  }

  bool hasMipmaps() const override {
    return source->hasMipmaps();
  }

  const std::shared_ptr<ColorSpace>& colorSpace() const override {
    return source->colorSpace();
  }

  std::shared_ptr<Image> makeRasterized() const override;

 protected:
  Type type() const override {
    return Type::Rasterized;
  }

  UniqueKey getImageKey() const override {
    UniqueKey storage;
    const auto& key = getTextureKey(&storage);
    if (&key == &storage) {
      return storage;
    }
    return key;
  }

  std::shared_ptr<TextureProxy> lockTextureProxy(const TPArgs& args) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override;

  std::shared_ptr<Image> onMakeScaled(int newWidth, int newHeight,
                                      const SamplingOptions& sampling) const override;

  std::shared_ptr<Image> onPrepareDecoded(Context* context, DecodeMode mode) const override;

  std::shared_ptr<Image> onMakeMipmapped(bool enabled) const override;

 private:
  float getCacheScale(float drawScale) const;

  // Borrow the base key for ordinary lookups. Variant keys live in the caller's storage.
  const UniqueKey& getTextureKey(UniqueKey* storage, float cacheScale = 1.0f) const;

  const UniqueKey& baseKey() const;

  mutable std::once_flag keyOnce;
  mutable UniqueKey uniqueKey;

  std::shared_ptr<Image> source = nullptr;
};
}  // namespace tgfx
