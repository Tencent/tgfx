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
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the unrolled binary-search gradient colorizer
/// (src/gpu/shaders/glsl/fn/ops/unrolled_binary_gradient.inc):
///   vec4 tgfxUnrolledBinaryGradient(vec4 color, int intervalCount, vec4 scale0_1, ...,
///                                   vec4 bias14_15, vec4 thresholds1_7, vec4 thresholds9_13)
/// Consumed by GLSLUnrolledBinaryGradientColorizer; the slots past the interval count are zeroed
/// by the caller's uniform fallback.
struct UnrolledBinaryGradientOp {
#define TGXX_UNROLLED_GRADIENT_INPUTS(X) \
  X(Float4, color)                       \
  X(Int1, intervalCount)                 \
  X(Float4, scale0_1)                    \
  X(Float4, scale2_3)                    \
  X(Float4, scale4_5)                    \
  X(Float4, scale6_7)                    \
  X(Float4, scale8_9)                    \
  X(Float4, scale10_11)                  \
  X(Float4, scale12_13)                  \
  X(Float4, scale14_15)                  \
  X(Float4, bias0_1)                     \
  X(Float4, bias2_3)                     \
  X(Float4, bias4_5)                     \
  X(Float4, bias6_7)                     \
  X(Float4, bias8_9)                     \
  X(Float4, bias10_11)                   \
  X(Float4, bias12_13)                   \
  X(Float4, bias14_15)                   \
  X(Float4, thresholds1_7)               \
  X(Float4, thresholds9_13)

  TGFX_OP_DEFINE(TGXX_UNROLLED_GRADIENT_INPUTS, Float4, UnrolledBinaryGradient,
                 "tgfxUnrolledBinaryGradient", "fn/ops/unrolled_binary_gradient.inc")
};
#undef TGXX_UNROLLED_GRADIENT_INPUTS

}  // namespace tgfx
