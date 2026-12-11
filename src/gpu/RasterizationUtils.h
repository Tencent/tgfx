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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <functional>
#include "gpu/TPArgs.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

using RasterizedFragmentProcessorFactory = std::function<PlacementPtr<FragmentProcessor>(
    const FPArgs& args, const Matrix& sourceMatrix, float scaleX, float scaleY)>;

/**
 * Rasterizes the fragment processor returned by makeProcessor into a texture proxy.
 * renderBounds is expressed in source-image coordinates. Draw scales above 1 are treated as 1.
 * The target size comes from renderBounds and drawScale; callers that need a different sizing
 * policy, such as an intermediate texture budget, must pre-scale their source bounds. Render target
 * creation fails when the requested target exceeds backend limits. The factory receives FP args,
 * the source matrix, and the actual horizontal and vertical scale factors after rounding.
 */
std::shared_ptr<TextureProxy> RasterizeFragmentProcessor(
    const TPArgs& args, const Rect& renderBounds, bool alphaOnly,
    const RasterizedFragmentProcessorFactory& makeProcessor);

}  // namespace tgfx
