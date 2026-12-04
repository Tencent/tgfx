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

/// The C++ declaration of the non-AA rounded-rect edge coverage
/// (src/gpu/shaders/glsl/geometry/rrect_coverage.inc):
///   float nonAARRectCoverage(vec2 localCoord, vec4 rectBounds, vec2 radii, vec2 strokeWidth,
///                            int strokeEnabled)
/// Consumed by GLSLNonAARRectGeometryProcessor.
struct NonAARRectCoverageOp {
#define TGFX_NONAA_RRECT_COVERAGE_INPUTS(X) \
  X(Float2, localCoord)                     \
  X(Float4, rectBounds)                     \
  X(Float2, radii)                          \
  X(Float2, strokeWidth)                    \
  X(Int1, strokeEnabled)

  TGFX_OP_DEFINE(TGFX_NONAA_RRECT_COVERAGE_INPUTS, Float1, NonAARRectCoverage, "nonAARRectCoverage",
                 "geometry/rrect_coverage.inc")
};
#undef TGFX_NONAA_RRECT_COVERAGE_INPUTS

}  // namespace tgfx
