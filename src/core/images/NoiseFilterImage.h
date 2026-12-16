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

#include "core/images/ImageCapabilities.h"
#include "tgfx/core/Image.h"

namespace tgfx {
class FilterImage;
class RasterizedImage;

/**
 * Deferred Noise filter output. A root evaluation request can materialize only the output window
 * it actually needs, while makeRasterized() returns a stable full-image RasterizedImage snapshot.
 */
class NoiseFilterImage : public Image,
                         public WindowSamplingSource,
                         public CompositeSourceProvider {
 public:
  static std::shared_ptr<NoiseFilterImage> Make(std::shared_ptr<FilterImage> filterImage,
                                                CompositeSource compositeSource);

  int width() const override;

  int height() const override;

  bool isAlphaOnly() const override;

  bool isFullyDecoded() const override;

  bool hasMipmaps() const override;

  const std::shared_ptr<ColorSpace>& colorSpace() const override;

  std::shared_ptr<Image> makeRasterized() const override;

  bool isWindowSamplingInvariant() const override;

  /**
   * Locks a texture containing this Noise result for windowRect. The returned texture origin
   * corresponds to windowRect's top-left corner. The texture is rendered at the normalized
   * drawScale of args.
   */
  std::shared_ptr<TextureProxy> lockTextureProxyForWindow(const Rect& windowRect,
                                                          const FPArgs& args) const override;

  /**
   * If this image is a deferred composite, returns the unfiltered source, overlay shader, and blend
   * mode so a sampling consumer can fold the overlay evaluation into its own shader.
   */
  bool getCompositeSource(CompositeSource* source) const override;

 protected:
  Type type() const override {
    return Type::NoiseFilter;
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
  NoiseFilterImage(std::shared_ptr<FilterImage> filterImage,
                   CompositeSource compositeSource, std::shared_ptr<RasterizedImage> fullSnapshot);

  bool canUseWindow(const FPArgs& args, const SamplingArgs& samplingArgs,
                    const Matrix* uvMatrix) const;

  PlacementPtr<FragmentProcessor> makeFullProcessor(const FPArgs& args,
                                                    const SamplingArgs& samplingArgs,
                                                    const Matrix* uvMatrix) const;

  std::shared_ptr<TextureProxy> lockWindowTextureProxy(const Rect& windowRect,
                                                       const FPArgs& args) const;

  std::shared_ptr<FilterImage> filterImage = nullptr;
  CompositeSource compositeSource = {};
  std::shared_ptr<RasterizedImage> fullSnapshot = nullptr;
};
}  // namespace tgfx
