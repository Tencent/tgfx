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

/// The C++ declaration of the rect shape blur coverage
/// (src/gpu/shaders/glsl/fn/effects/shape_blur_rect.inc):
///   float shapeBlurRectCoverage(coord, halfSize)
/// Consumed by GLSLRectBlurFragmentProcessor.
struct ShapeBlurRectCoverageOp {
#define TGXX_SHAPEBLURRECTCOVERAGE_INPUTS(X) \
  X(HighpFloat2, coord) \
  X(HighpFloat2, halfSize)

  TGFX_OP_DEFINE(TGXX_SHAPEBLURRECTCOVERAGE_INPUTS, Float1, ShapeBlurRectCoverage, "shapeBlurRectCoverage", "fn/effects/shape_blur_rect.inc")
};
#undef TGXX_SHAPEBLURRECTCOVERAGE_INPUTS

}  // namespace tgfx
