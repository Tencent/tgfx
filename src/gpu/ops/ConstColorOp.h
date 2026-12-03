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

/// The C++ declaration of the constant color operator
/// (src/gpu/shaders/glsl/fn/ops/const_color.inc):
///   vec4 pmApplyConstColor(vec4 constColor, vec4 inputColor, int inputMode)
/// Consumed by GLSLConstColorProcessor; constColor is uploaded, inputMode bakes at the call.
struct ConstColorOp {
#define TGXX_CONST_COLOR_INPUTS(X) \
  X(Float4, constColor)            \
  X(Float4, inputColor)            \
  X(Int1, inputMode)

  TGFX_OP_DEFINE(TGXX_CONST_COLOR_INPUTS, Float4, ConstColor, "pmApplyConstColor",
                 "fn/ops/const_color.inc")
};
#undef TGXX_CONST_COLOR_INPUTS

}  // namespace tgfx
