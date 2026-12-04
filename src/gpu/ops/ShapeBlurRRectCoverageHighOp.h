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

/// The C++ declaration of the high-quadrature rounded-rect shape blur coverage
/// (src/gpu/shaders/glsl/fn/effects/shape_blur_rrect_high.inc):
///   float shapeBlurRRectCoverageHigh(coord, halfSize, corner)
/// Consumed by GLSLRRectBlurFragmentProcessor.
struct ShapeBlurRRectCoverageHighOp {
#define TGFX_SHAPEBLURRRECTCOVERAGEHIGH_INPUTS(X) \
  X(Float2, coord)                                \
  X(Float2, halfSize)                             \
  X(Float2, corner)

  TGFX_OP_DEFINE(TGFX_SHAPEBLURRRECTCOVERAGEHIGH_INPUTS, Float1, ShapeBlurRRectCoverageHigh,
                 "shapeBlurRRectCoverageHigh", "fn/effects/shape_blur_rrect_high.inc")
};
#undef TGFX_SHAPEBLURRRECTCOVERAGEHIGH_INPUTS

}  // namespace tgfx
