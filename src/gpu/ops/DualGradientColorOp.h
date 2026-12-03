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

/// The C++ declaration of the dual-interval colorizer
/// (src/gpu/shaders/glsl/fn/source/tgfx_dual_gradient_color.inc):
///   vec4 tgfxDualGradientColor(float t, vec4 scale01, vec4 bias01, vec4 scale23, vec4 bias23,
///                              float threshold)
/// Consumed by GLSLDualIntervalGradientColorizer; all four tables and the threshold are uploaded.
struct DualGradientColorOp {
#define TGXX_DUAL_GRADIENT_INPUTS(X) \
  X(Float1, t)                       \
  X(Float4, scale01)                 \
  X(Float4, bias01)                  \
  X(Float4, scale23)                 \
  X(Float4, bias23)                  \
  X(Float1, threshold)

  TGFX_OP_DEFINE(TGXX_DUAL_GRADIENT_INPUTS, Float4, DualGradientColor, "tgfxDualGradientColor",
                 "fn/source/tgfx_dual_gradient_color.inc")
};
#undef TGXX_DUAL_GRADIENT_INPUTS

}  // namespace tgfx
