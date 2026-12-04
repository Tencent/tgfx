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

/// The C++ declaration of the hairline quad edge coverage
/// (src/gpu/shaders/glsl/geometry/hairline_quad_coverage.inc):
///   float hairlineQuadEdgeCoverage(vec4 hairQuadEdge, float coverageScale, int aaEnabled)
/// Consumed by GLSLHairlineQuadGeometryProcessor.
struct HairlineQuadCoverageOp {
#define TGFX_HAIRLINE_QUAD_COVERAGE_INPUTS(X) \
  X(Float4, hairQuadEdge)                     \
  X(Float1, coverageScale)                    \
  X(Int1, aaEnabled)

  TGFX_OP_DEFINE(TGFX_HAIRLINE_QUAD_COVERAGE_INPUTS, Float1, HairlineQuadCoverage,
                 "hairlineQuadEdgeCoverage", "geometry/hairline_quad_coverage.inc")
};
#undef TGFX_HAIRLINE_QUAD_COVERAGE_INPUTS

}  // namespace tgfx
