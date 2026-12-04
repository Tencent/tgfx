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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the one-dimensional gaussian blur kernel
/// (src/gpu/shaders/glsl/fn/source/gaussianBlur1D.inc):
///   vec4 gaussianBlur1D(sourceSampler, baseCoord, tapStep, tapRadius, sourceSubset, subsetEnabled, tiledSource, tiledModeX, tiledModeY, tiledSubset, tiledClamp, tiledDimension, seamBlend, borderPass, kernelSlot0, kernelSlot1, kernelSlot2, kernelSlot3, kernelSlot4, kernelSlot5, kernelSlot6, kernelSlot7, kernelSlot8, kernelSlot9, kernelSlot10, kernelSlot11, kernelSlot12, kernelSlot13, kernelSlot14, kernelSlot15, kernelSlot16)
/// Consumed by GLSLGaussianBlur1DFragmentProcessor.
struct GaussianBlur1DOp {
#define TGFX_GAUSSIANBLUR1D_INPUTS(X) \
  X(Texture2D, sourceSampler)         \
  X(Float2, baseCoord)                \
  X(Float2, tapStep)                  \
  X(IntSlot, tapRadius)               \
  X(Float4, sourceSubset)             \
  X(Int1, subsetEnabled)              \
  X(Int1, tiledSource)                \
  X(Int1, tiledModeX)                 \
  X(Int1, tiledModeY)                 \
  X(Float4, tiledSubset)              \
  X(Float4, tiledClamp)               \
  X(Float2, tiledDimension)           \
  X(Int1, seamBlend)                  \
  X(Int1, borderPass)                 \
  X(Float4, kernelSlot0)              \
  X(Float4, kernelSlot1)              \
  X(Float4, kernelSlot2)              \
  X(Float4, kernelSlot3)              \
  X(Float4, kernelSlot4)              \
  X(Float4, kernelSlot5)              \
  X(Float4, kernelSlot6)              \
  X(Float4, kernelSlot7)              \
  X(Float4, kernelSlot8)              \
  X(Float4, kernelSlot9)              \
  X(Float4, kernelSlot10)             \
  X(Float4, kernelSlot11)             \
  X(Float4, kernelSlot12)             \
  X(Float4, kernelSlot13)             \
  X(Float4, kernelSlot14)             \
  X(Float4, kernelSlot15)             \
  X(Float4, kernelSlot16)

  TGFX_OP_DEFINE(TGFX_GAUSSIANBLUR1D_INPUTS, Float4, GaussianBlur1D, "gaussianBlur1D",
                 "fn/source/gaussianBlur1D.inc")
};
#undef TGFX_GAUSSIANBLUR1D_INPUTS

}  // namespace tgfx
