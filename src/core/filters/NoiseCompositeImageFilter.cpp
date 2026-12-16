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

#include "core/filters/NoiseCompositeImageFilter.h"
#include "gpu/processors/ConstColorProcessor.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/OverlayCompositeFragmentProcessor.h"

namespace tgfx {

PlacementPtr<FragmentProcessor> NoiseCompositeImageFilter::asFragmentProcessor(
    std::shared_ptr<Image> source, const FPArgs& args, const SamplingOptions& sampling,
    SrcRectConstraint constraint, const Matrix* uvMatrix) const {
  // NoiseFilterImage materializes through ImageFilter::lockTextureProxy, which always uses
  // default sampling and Fast constraint. Other direct invocations preserve the legacy graph so
  // the two source samples keep their original sampling bases.
  if (args.context != nullptr && noiseOverlayShader != nullptr && sampling == SamplingOptions() &&
      constraint == SrcRectConstraint::Fast) {
    if (blendMode == BlendMode::Clear) {
      return ConstColorProcessor::Make(args.context->drawingAllocator(), PMColor::Transparent(),
                                       InputMode::Ignore);
    }
    if (blendMode == BlendMode::Dst) {
      return FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
    }
    auto sourceProcessor = FragmentProcessor::Make(source, args, sampling, constraint, uvMatrix);
    auto noiseProcessor = FragmentProcessor::Make(noiseOverlayShader, args, uvMatrix);
    if (sourceProcessor != nullptr && noiseProcessor != nullptr) {
      auto result = OverlayCompositeFragmentProcessor::Make(args.context->drawingAllocator(),
                                                            std::move(sourceProcessor),
                                                            std::move(noiseProcessor), blendMode);
      if (result != nullptr) {
        return result;
      }
    }
  }
  return BlendImageFilter::asFragmentProcessor(std::move(source), args, sampling, constraint,
                                               uvMatrix);
}

}  // namespace tgfx
