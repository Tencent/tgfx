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

#include "gpu/processors/NoiseOverlayFragmentProcessor.h"
#include "core/utils/NoiseFilterMath.h"
#include "gpu/processors/AlphaThresholdFragmentProcessor.h"
#include "gpu/processors/ColorMatrixFragmentProcessor.h"
#include "gpu/processors/ConstColorProcessor.h"

namespace tgfx {

NoiseOverlayFragmentProcessor::NoiseOverlayFragmentProcessor(BlockAllocator* allocator,
                                                             PlacementPtr<FragmentProcessor> noise,
                                                             const NoiseOverlayParams& params,
                                                             PMColor firstColor,
                                                             PMColor secondColor)
    : FragmentProcessor(ClassID()), params(params) {
  noiseIndex = registerChildProcessor(std::move(noise));
  lumaIndex =
      registerChildProcessor(ColorMatrixFragmentProcessor::Make(allocator, NoiseLumaMatrix()));
  upperDarkIndex = registerChildProcessor(
      AlphaThresholdFragmentProcessor::Make(allocator, params.darkUpperThreshold));
  if (params.darkLowerThreshold > 0.0f) {
    lowerDarkIndex = registerChildProcessor(
        AlphaThresholdFragmentProcessor::Make(allocator, params.darkLowerThreshold));
  }
  if (params.mode == NoiseOverlayMode::Mono) {
    firstColorIndex =
        registerChildProcessor(ConstColorProcessor::Make(allocator, firstColor, InputMode::Ignore));
  } else if (params.mode == NoiseOverlayMode::Duo) {
    upperBrightIndex = registerChildProcessor(
        AlphaThresholdFragmentProcessor::Make(allocator, params.brightUpperThreshold));
    if (params.brightLowerThreshold > 0.0f) {
      lowerBrightIndex = registerChildProcessor(
          AlphaThresholdFragmentProcessor::Make(allocator, params.brightLowerThreshold));
    }
    firstColorIndex =
        registerChildProcessor(ConstColorProcessor::Make(allocator, firstColor, InputMode::Ignore));
    secondColorIndex = registerChildProcessor(
        ConstColorProcessor::Make(allocator, secondColor, InputMode::Ignore));
  } else {
    contrastIndex = registerChildProcessor(
        ColorMatrixFragmentProcessor::Make(allocator, NoiseContrastMatrix()));
    alphaScaleIndex = registerChildProcessor(
        ColorMatrixFragmentProcessor::Make(allocator, NoiseAlphaScaleMatrix(params.opacity)));
  }
}

void NoiseOverlayFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = static_cast<uint32_t>(params.mode);
  if (params.darkLowerThreshold > 0.0f) {
    flags |= 4u;
  }
  if (params.mode == NoiseOverlayMode::Duo && params.brightLowerThreshold > 0.0f) {
    flags |= 8u;
  }
  bytesKey->write(flags);
}

}  // namespace tgfx
