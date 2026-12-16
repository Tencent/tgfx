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
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "core/filters/BlendImageFilter.h"
#include "core/images/ImageCapabilities.h"

namespace tgfx {

/**
 * NoiseFilter's outer filter. It keeps the legacy BlendImageFilter graph for non-default sampling
 * and export compatibility, and fuses source clipping and blending into one processor when the
 * ImageFilter materialization path uses default sampling.
 */
class NoiseCompositeImageFilter : public BlendImageFilter {
 public:
  NoiseCompositeImageFilter(const CompositeSource& composite,
                            std::shared_ptr<Shader> legacyShader)
      : BlendImageFilter(composite.blendMode, std::move(legacyShader)),
        noiseOverlayShader(composite.overlayShader) {
  }

 protected:
  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image> source,
                                                      const FPArgs& args,
                                                      const SamplingOptions& sampling,
                                                      SrcRectConstraint constraint,
                                                      const Matrix* uvMatrix) const override;

 private:
  std::shared_ptr<Shader> noiseOverlayShader = nullptr;
};

}  // namespace tgfx
