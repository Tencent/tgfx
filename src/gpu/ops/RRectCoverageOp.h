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

/// The C++ declaration of the rounded-rect coverage effect
/// (src/gpu/shaders/glsl/fn/ops/rrect_effect.inc):
///   vec4 pmRRectEffect(vec4 color, vec2 fragCoord, vec4 rect, vec4 radiiX, vec4 radiiY,
///                      float antiAlias, mat3 deviceToLocal)
/// Consumed by GLSLRRectEffect; every input is an uploaded uniform or the fragment coordinate.
struct RRectCoverageOp {
#define TGFX_RRECT_COVERAGE_INPUTS(X) \
  X(Float4, color)                    \
  X(Float2, fragCoord)                \
  X(Float4, rect)                     \
  X(Float4, radiiX)                   \
  X(Float4, radiiY)                   \
  X(Float1, antiAlias)                \
  X(Float3x3, deviceToLocal)

  TGFX_OP_DEFINE(TGFX_RRECT_COVERAGE_INPUTS, Float4, RRectCoverage, "pmRRectEffect",
                 "fn/ops/rrect_effect.inc")
};
#undef TGFX_RRECT_COVERAGE_INPUTS

}  // namespace tgfx
