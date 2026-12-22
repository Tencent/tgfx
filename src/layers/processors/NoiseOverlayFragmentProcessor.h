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

#include "gpu/processors/FragmentProcessor.h"
#include "layers/shaders/NoiseOverlayShader.h"

namespace tgfx {

class NoiseOverlayFragmentProcessor : public FragmentProcessor {
 public:
  static PlacementPtr<NoiseOverlayFragmentProcessor> Make(BlockAllocator* allocator,
                                                          PlacementPtr<FragmentProcessor> noise,
                                                          const NoiseOverlayParams& params,
                                                          PMColor firstColor, PMColor secondColor);

  std::string name() const override {
    return "NoiseOverlayFragmentProcessor";
  }

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  NoiseOverlayFragmentProcessor(BlockAllocator* allocator, PlacementPtr<FragmentProcessor> noise,
                                const NoiseOverlayParams& params, PMColor firstColor,
                                PMColor secondColor);

  NoiseOverlayParams params = {};
  size_t noiseIndex = 0;
  size_t lumaIndex = 0;
  size_t upperDarkIndex = 0;
  size_t lowerDarkIndex = 0;
  size_t upperBrightIndex = 0;
  size_t lowerBrightIndex = 0;
  size_t contrastIndex = 0;
  size_t alphaScaleIndex = 0;
  size_t firstColorIndex = 0;
  size_t secondColorIndex = 0;
};

}  // namespace tgfx
