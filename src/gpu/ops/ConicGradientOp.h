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
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the conic gradient ramp position
/// (src/gpu/shaders/glsl/fn/source/tgfx_conic_gradient_t.inc):
///   highp float tgfxConicGradientT(highp vec2 coord, highp float bias, highp float scale)
/// Consumed by GLSLConicGradientLayout; bias and scale come from its onSetData uploads.
struct ConicGradientOp {
#define TGFX_CONIC_GRADIENT_INPUTS(X) \
  X(Float2, coord)                    \
  X(Float1, bias)                     \
  X(Float1, scale)

  TGFX_OP_DEFINE(TGFX_CONIC_GRADIENT_INPUTS, Float1, ConicGradient, "tgfxConicGradientT",
                 "fn/source/tgfx_conic_gradient_t.inc")
};
#undef TGFX_CONIC_GRADIENT_INPUTS

}  // namespace tgfx
