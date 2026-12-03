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

/// The C++ declaration of the ellipse edge coverage
/// (src/gpu/shaders/glsl/geometry/ellipse_coverage.inc):
///   float ellipseEdgeCoverage(vec2 ellipseOffsets, vec4 ellipseRadii, int strokeEnabled)
/// Consumed by GLSLEllipseGeometryProcessor from varyings and baked constants.
struct EllipseCoverageOp {
#define TGXX_ELLIPSE_COVERAGE_INPUTS(X) \
  X(Float2, ellipseOffsets)             \
  X(Float4, ellipseRadii)               \
  X(Int1, strokeEnabled)

  TGFX_OP_DEFINE(TGXX_ELLIPSE_COVERAGE_INPUTS, Float1, EllipseCoverage, "ellipseEdgeCoverage",
                 "geometry/ellipse_coverage.inc")
};
#undef TGXX_ELLIPSE_COVERAGE_INPUTS

}  // namespace tgfx
