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

#pragma once

#include "core/images/SubsetImage.h"
#include "gpu/TPArgs.h"
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/ImageFilter.h"

namespace tgfx {
/**
 * Describes a filtered image whose output clips an overlay shader by the source alpha with SrcIn
 * and blends it over the source in the same source-pixel coordinate space. The overlay has the
 * source dimensions; sampling consumers may fold this composition into their own shader when they
 * preserve that contract and do not request mipmaps or perspective sampling.
 */
struct OverlayCompositeSource {
  std::shared_ptr<Image> source = nullptr;
  std::shared_ptr<Shader> overlayShader = nullptr;
  BlendMode blendMode = BlendMode::SrcOver;

  bool isValid() const {
    return source != nullptr && overlayShader != nullptr;
  }
};

/**
 * FilterImage wraps an existing image and applies an ImageFilter to it.
 */
class FilterImage : public SubsetImage {
 public:
  /**
   * Creates a new FilterImage from the given source image, filter, and clipRect.
   */
  static std::shared_ptr<Image> MakeFrom(std::shared_ptr<Image> source,
                                         std::shared_ptr<ImageFilter> filter,
                                         Point* offset = nullptr, const Rect* clipRect = nullptr);

  int width() const override {
    return static_cast<int>(bounds.width());
  }

  int height() const override {
    return static_cast<int>(bounds.height());
  }

  std::shared_ptr<ImageFilter> filter = nullptr;

  const std::shared_ptr<ColorSpace>& colorSpace() const override {
    return source->colorSpace();
  }

  /**
   * Returns true when a 1:1 source-aligned window texture is a faithful base-level representation
   * of this filtered image for the requested sampling. Implementations that require a full mip
   * chain must return false when the sampling requests mipmaps.
   */
  virtual bool isWindowSamplingInvariant(const SamplingOptions&) const {
    return false;
  }

  /**
   * Locks a texture containing this filtered image for windowRect when window sampling is
   * supported. The returned texture origin corresponds to windowRect's top-left corner. Callers
   * must first confirm that sampling is supported; this method creates a base-level window.
   */
  virtual std::shared_ptr<TextureProxy> lockTextureProxyForWindow(const Rect&,
                                                                  const FPArgs&) const {
    return nullptr;
  }

  /**
   * Returns the unfiltered source, overlay shader, and blend mode when this filtered image can be
   * folded into a consumer shader. The overlay is clipped to source alpha with SrcIn and blended
   * over the source in source-pixel coordinates. The default implementation exposes no composite.
   */
  virtual bool getOverlayCompositeSource(OverlayCompositeSource*) const {
    return false;
  }

 protected:
  Type type() const override {
    return Type::Filter;
  }

  FilterImage(std::shared_ptr<Image> source, const Rect& bounds,
              std::shared_ptr<ImageFilter> filter);

  std::shared_ptr<Image> onCloneWith(std::shared_ptr<Image> newSource) const override;

  std::shared_ptr<Image> onMakeSubset(const Rect& subset) const override;

  std::shared_ptr<Image> onMakeWithFilter(std::shared_ptr<ImageFilter> filter, Point* offset,
                                          const Rect* clipRect) const override;

  std::shared_ptr<Image> onMakeScaled(int newWidth, int newHeight,
                                      const SamplingOptions& sampling) const override;

  ISize getRasterizedSize(float scale) const override;

  std::shared_ptr<TextureProxy> lockTextureProxy(const TPArgs& args) const override;

  /**
   * Locks a texture whose target dimensions and source-to-texel transform are defined explicitly
   * by a fixed grid. localBounds is in local image coordinates; the target maps to source bounds
   * using the separate axis scales. Used by deferred filtered images that must share one lattice
   * across windows.
   */
  std::shared_ptr<TextureProxy> lockTextureProxyForGrid(const Rect& localBounds, int width,
                                                        int height, float scaleX, float scaleY,
                                                        const TPArgs& args) const;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override;

 private:
  friend class NoiseFilterImage;

  static std::shared_ptr<Image> Wrap(std::shared_ptr<Image> source, const Rect& bounds,
                                     std::shared_ptr<ImageFilter> filter);

  std::shared_ptr<TextureProxy> lockTextureProxyForLocalBounds(const Rect& localBounds,
                                                               const TPArgs& args) const;
};
}  // namespace tgfx
