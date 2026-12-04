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

/// The C++ declaration of the multiply-alpha epilogue
/// (src/gpu/shaders/glsl/fn/ops/mul_alpha.inc):
///   vec4 tgfxMulAlpha(float4 color, float4 alphaSource)
/// Consumed by GLSLXfermodeFragmentProcessor.
struct MulAlphaOp {
#define TGFX_MULALPHA_INPUTS(X) \
  X(Float4, color)              \
  X(Float4, alphaSource)

  TGFX_OP_DEFINE(TGFX_MULALPHA_INPUTS, Float4, MulAlpha, "tgfxMulAlpha", "fn/ops/mul_alpha.inc")
};
#undef TGFX_MULALPHA_INPUTS

}  // namespace tgfx
