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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <array>
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

struct GlassHeightFieldProcessorParams {
  int width = 0;
  int height = 0;
  Point fieldOrigin = {};
  Point pixelToLayerPixel = {1.0f, 1.0f};
  float jumpStep = 1.0f;
  float distanceRangeLayerPixels = 1.0f;
  bool distanceOnly = false;
};

PlacementPtr<FragmentProcessor> MakeGlassHeightFieldSeedProcessor(
    BlockAllocator* allocator, std::array<PlacementPtr<FragmentProcessor>, 9> coverage,
    const GlassHeightFieldProcessorParams& params);

PlacementPtr<FragmentProcessor> MakeGlassHeightFieldJumpProcessor(
    BlockAllocator* allocator, std::array<PlacementPtr<FragmentProcessor>, 9> seeds,
    const GlassHeightFieldProcessorParams& params);

PlacementPtr<FragmentProcessor> MakeGlassHeightFieldResolveProcessor(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> seeds,
    PlacementPtr<FragmentProcessor> coverage, const GlassHeightFieldProcessorParams& params);

}  // namespace tgfx
