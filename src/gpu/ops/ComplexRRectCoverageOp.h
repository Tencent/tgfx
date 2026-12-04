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

/// The C++ declaration of the variable-radius rounded-rect edge coverage
/// (src/gpu/shaders/glsl/geometry/complex_rrect_coverage.inc):
///   float complexRRectCoverage(vec2 localCoord, vec4 rectBounds, vec4 xRadii, vec4 yRadii,
///                              vec2 strokeWidth, int strokeEnabled)
/// Consumed by GLSLComplexNonAARRectGeometryProcessor.
struct ComplexRRectCoverageOp {
#define TGFX_COMPLEX_RRECT_COVERAGE_INPUTS(X) \
  X(Float2, localCoord)                       \
  X(Float4, rectBounds)                       \
  X(Float4, xRadii)                           \
  X(Float4, yRadii)                           \
  X(Float2, strokeWidth)                      \
  X(Int1, strokeEnabled)

  TGFX_OP_DEFINE(TGFX_COMPLEX_RRECT_COVERAGE_INPUTS, Float1, ComplexRRectCoverage,
                 "complexRRectCoverage", "geometry/complex_rrect_coverage.inc")
};
#undef TGFX_COMPLEX_RRECT_COVERAGE_INPUTS

}  // namespace tgfx
