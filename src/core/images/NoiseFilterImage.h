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

#include "core/images/NoiseCompositeSource.h"
#include "core/images/RasterizedImage.h"

namespace tgfx {
class FilterImage;

/**
 * Noise filter output that retains RasterizedImage's full snapshot contract while allowing a root
 * evaluation request to materialize only the output window it actually needs.
 */
class NoiseFilterImage : public RasterizedImage {
 public:
  static std::shared_ptr<NoiseFilterImage> Make(std::shared_ptr<FilterImage> filterImage,
                                                std::shared_ptr<Shader> noiseOverlayShader,
                                                BlendMode blendMode);

  // Explicit snapshot requests must bypass windowed evaluation and return a full RasterizedImage.
  std::shared_ptr<Image> makeRasterized() const override;

  std::shared_ptr<TextureProxy> lockTextureProxyForWindow(const Rect& windowRect,
                                                          const FPArgs& args) const override;

  // Noise blends are pixel-local, so a 1:1 source-aligned window matches the full image.
  bool isWindowSamplingInvariant() const override {
    return true;
  }

  bool getNoiseCompositeSource(NoiseCompositeSource* source) const override;

 protected:
  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override;

 private:
  NoiseFilterImage(std::shared_ptr<FilterImage> filterImage,
                   std::shared_ptr<Shader> noiseOverlayShader, BlendMode blendMode);

  bool CanUseWindow(const FPArgs& args, const SamplingArgs& samplingArgs,
                    const Matrix* uvMatrix) const;

  PlacementPtr<FragmentProcessor> MakeFullProcessor(const FPArgs& args,
                                                    const SamplingArgs& samplingArgs,
                                                    const Matrix* uvMatrix) const;

  std::shared_ptr<TextureProxy> LockWindowTextureProxy(const Rect& windowRect,
                                                       const FPArgs& args) const;

  std::shared_ptr<FilterImage> filterImage = nullptr;
  std::shared_ptr<Shader> noiseOverlayShader = nullptr;
  BlendMode blendMode = BlendMode::SrcOver;
};
}  // namespace tgfx
