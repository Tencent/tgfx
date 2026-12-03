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

/// The C++ declaration of the round-stroke-rect coverage
/// (src/gpu/shaders/glsl/geometry/round_stroke_rect_coverage.inc):
///   float roundStrokeRectCoverage(vec2 offsets, vec2 ellipseRadii, float vertexCoverage, int aa)
/// Consumed by GLSLRoundStrokeRectGeometryProcessor.
struct RoundStrokeRectCoverageOp {
#define TGXX_ROUND_STROKE_RECT_COVERAGE_INPUTS(X) \
  X(Float2, offsets)                              \
  X(Float2, ellipseRadii)                         \
  X(Float1, vertexCoverage)                       \
  X(Int1, aa)

  TGFX_OP_DEFINE(TGXX_ROUND_STROKE_RECT_COVERAGE_INPUTS, Float1, RoundStrokeRectCoverage,
                 "roundStrokeRectCoverage", "geometry/round_stroke_rect_coverage.inc")
};
#undef TGXX_ROUND_STROKE_RECT_COVERAGE_INPUTS

}  // namespace tgfx
