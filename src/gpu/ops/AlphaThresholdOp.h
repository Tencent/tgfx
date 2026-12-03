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

/// The C++ declaration of the alpha threshold operator
/// (src/gpu/shaders/glsl/fn/ops/alpha_threshold.inc):
///   vec4 pmApplyAlphaThreshold(vec4 color, float threshold)
/// Consumed by GLSLAlphaThresholdFragmentProcessor; the threshold is uploaded.
struct AlphaThresholdOp {
#define TGXX_ALPHA_THRESHOLD_INPUTS(X) \
  X(Float4, color)                     \
  X(Float1, threshold)

  TGFX_OP_DEFINE(TGXX_ALPHA_THRESHOLD_INPUTS, Float4, AlphaThreshold, "pmApplyAlphaThreshold",
                 "fn/ops/alpha_threshold.inc")
};
#undef TGXX_ALPHA_THRESHOLD_INPUTS

}  // namespace tgfx
