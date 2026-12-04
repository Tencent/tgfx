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

/// The C++ declaration of the clamped gradient ramp
/// (src/gpu/shaders/glsl/fn/effects/tgx_clamped_gradient.inc):
///   vec4 tgfxClampedGradient(float4 t, float4 colorized, float4 inputColor, float4 leftBorder, float4 rightBorder)
/// Consumed by GLSLClampedGradientEffect.
struct ClampedGradientOp {
#define TGFX_CLAMPEDGRADIENT_INPUTS(X) \
  X(Float4, t)                         \
  X(Float4, colorized)                 \
  X(Float4, inputColor)                \
  X(Float4, leftBorder)                \
  X(Float4, rightBorder)

  TGFX_OP_DEFINE(TGFX_CLAMPEDGRADIENT_INPUTS, Float4, ClampedGradient, "tgfxClampedGradient",
                 "fn/effects/tgx_clamped_gradient.inc")
};
#undef TGFX_CLAMPEDGRADIENT_INPUTS

}  // namespace tgfx
