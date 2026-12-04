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

/// The C++ declaration of the signed-distance coverage of the inner shadow mask
/// (src/gpu/shaders/glsl/fn/effects/shape_mask_coverage.inc):
///   float shapeMaskCoverage(sdf)
/// Consumed by the inner shadow processors.
struct ShapeMaskCoverageOp {
#define TGFX_SHAPEMASKCOVERAGE_INPUTS(X) X(Float1, sdf)

  TGFX_OP_DEFINE(TGFX_SHAPEMASKCOVERAGE_INPUTS, Float1, ShapeMaskCoverage, "shapeMaskCoverage",
                 "fn/effects/shape_mask_coverage.inc")
};
#undef TGFX_SHAPEMASKCOVERAGE_INPUTS

}  // namespace tgfx
