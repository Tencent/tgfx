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

#include "core/images/PixelImage.h"
#include "gpu/resources/ResourceKey.h"

namespace tgfx {
struct NoiseCompositeSource;

/**
 * RasterizedImage is an image that rasterizes another image and stores the result as a GPU texture
 * for repeated rendering.
 */
class RasterizedImage : public Image {
 public:
  RasterizedImage(UniqueKey uniqueKey, std::shared_ptr<Image> source);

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

  /**
   * Locks a texture containing this image at 1:1 source-pixel scale for windowRect. The returned
   * texture origin corresponds to windowRect's top-left corner and its pixels must match sampling
   * the full image at the same source coordinates. Returns nullptr when direct window
   * materialization is unsupported or windowRect is not aligned to integer source pixels inside
   * this image. Callers must only use this when isWindowSamplingInvariant() is true.
   */
  virtual std::shared_ptr<TextureProxy> lockTextureProxyForWindow(const Rect& windowRect,
                                                                  const FPArgs& args) const;

  /**
   * Returns true if sampling a 1:1 source-aligned window texture yields the same pixels as sampling
   * the full image at those source coordinates. Callers must keep the default false for filters
   * whose output depends on the requested window.
   */
  virtual bool isWindowSamplingInvariant() const;

  /**
   * If this image is a deferred Noise composite, returns the unfiltered source, overlay shader,
   * and blend mode so a consumer can evaluate it directly over a shared source window.
   */
  virtual bool getNoiseCompositeSource(NoiseCompositeSource* source) const;

 protected:
  Type type() const override {
    return Type::Rasterized;
  }

  std::shared_ptr<TextureProxy> lockTextureProxy(const TPArgs& args) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override;

  std::shared_ptr<Image> onMakeScaled(int newWidth, int newHeight,
                                      const SamplingOptions& sampling) const override;

  std::shared_ptr<Image> onMakeDecoded(Context* context, bool tryHardware) const override;

  std::shared_ptr<Image> onMakeMipmapped(bool enabled) const override;

 private:
  float getCacheScale(float drawScale) const;

  UniqueKey getTextureKey(float cacheScale = 1.0f) const;

  UniqueKey uniqueKey;

  std::shared_ptr<Image> source = nullptr;
};
}  // namespace tgfx
