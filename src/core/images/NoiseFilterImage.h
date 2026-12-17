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

#include "core/images/FilterImage.h"

namespace tgfx {
class RasterizedImage;

/**
 * Deferred Noise filter output. A root evaluation request can materialize only the output window
 * it actually needs, while makeRasterized() returns a stable full-image RasterizedImage snapshot.
 */
class NoiseFilterImage : public FilterImage {
 public:
  static std::shared_ptr<NoiseFilterImage> Make(std::shared_ptr<FilterImage> filterImage,
                                                OverlayCompositeSource compositeSource);

  std::shared_ptr<Image> makeRasterized() const override;

  bool isWindowSamplingInvariant(const SamplingOptions& sampling) const override;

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
  bool getOverlayCompositeSource(OverlayCompositeSource* source) const override;

 protected:
  std::shared_ptr<TextureProxy> lockTextureProxy(const TPArgs& args) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override;

  std::shared_ptr<Image> onMakeSubset(const Rect& subset) const override;

  std::shared_ptr<Image> onMakeWithFilter(std::shared_ptr<ImageFilter> filter, Point* offset,
                                          const Rect* clipRect) const override;

  std::shared_ptr<Image> onMakeScaled(int newWidth, int newHeight,
                                      const SamplingOptions& sampling) const override;

  std::shared_ptr<Image> onMakeDecoded(Context* context, bool tryHardware) const override;

  std::shared_ptr<Image> onMakeMipmapped(bool enabled) const override;

 private:
  struct WindowPlan {
    Rect sourceRect = {};
    int width = 0;
    int height = 0;
    float scaleX = 1.0f;
    float scaleY = 1.0f;

    bool isValid() const {
      return width > 0 && height > 0;
    }
  };

  NoiseFilterImage(std::shared_ptr<Image> source, const Rect& bounds,
                   std::shared_ptr<ImageFilter> filter, OverlayCompositeSource compositeSource,
                   std::shared_ptr<RasterizedImage> fullSnapshot);

  WindowPlan makeWindowPlan(const Rect& windowRect, float rasterScale) const;

  bool canUseWindow(const FPArgs& args, const SamplingArgs& samplingArgs,
                    const Matrix* uvMatrix) const;

  PlacementPtr<FragmentProcessor> makeFullProcessor(const FPArgs& args,
                                                    const SamplingArgs& samplingArgs,
                                                    const Matrix* uvMatrix) const;

  std::shared_ptr<TextureProxy> lockWindowTextureProxy(const WindowPlan& plan,
                                                       const FPArgs& args) const;

  OverlayCompositeSource compositeSource = {};
  std::shared_ptr<RasterizedImage> fullSnapshot = nullptr;
};
}  // namespace tgfx
