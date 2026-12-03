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

/// The C++ declaration of the diamond gradient ramp position
/// (src/gpu/shaders/glsl/fn/source/tgfx_diamond_gradient_t.inc):
///   highp float tgfxDiamondGradientT(highp vec2 coord)
/// Consumed by GLSLDiamondGradientLayout.
struct DiamondGradientOp {
#define TGXX_DIAMOND_GRADIENT_INPUTS(X) X(HighpFloat2, coord)

  TGFX_OP_DEFINE(TGXX_DIAMOND_GRADIENT_INPUTS, Float1, DiamondGradient, "tgfxDiamondGradientT",
                 "fn/source/tgfx_diamond_gradient_t.inc")
};
#undef TGXX_DIAMOND_GRADIENT_INPUTS

}  // namespace tgfx
