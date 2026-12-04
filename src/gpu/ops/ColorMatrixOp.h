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

/// The C++ declaration of the color matrix operator
/// (src/gpu/shaders/glsl/fn/ops/color_matrix.inc):
///   vec4 pmApplyColorMatrix(vec4 color, mat4 matrix, vec4 vector)
/// Consumed by GLSLColorMatrixFragmentProcessor; both the matrix and the translate are uploaded.
struct ColorMatrixOp {
#define TGFX_COLOR_MATRIX_INPUTS(X) \
  X(Float4, color)                  \
  X(Float4x4, matrix)               \
  X(Float4, vector)

  TGFX_OP_DEFINE(TGFX_COLOR_MATRIX_INPUTS, Float4, ColorMatrix, "pmApplyColorMatrix",
                 "fn/ops/color_matrix.inc")
};
#undef TGFX_COLOR_MATRIX_INPUTS

}  // namespace tgfx
