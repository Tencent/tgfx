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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the vertex position transform
/// (src/gpu/shaders/glsl/fn/source/tgfx_transform_position.inc).
/// Consumed by emitPositionTransformIR and every geometry processor's vertex path.
struct TransformPositionOp {
#define TGFX_TRANSFORMPOSITION_INPUTS(X) \
  X(Float3x3, matrix)                    \
  X(Float2, position)                    \
  X(Float2, offset)

  TGFX_OP_DEFINE(TGFX_TRANSFORMPOSITION_INPUTS, Float2, TransformPosition, "tgfxTransformPosition",
                 "fn/source/tgfx_transform_position.inc")
};
#undef TGFX_TRANSFORMPOSITION_INPUTS

}  // namespace tgfx
