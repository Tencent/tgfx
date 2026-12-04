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

/// The C++ declaration of one shader-tiled texture read
/// (src/gpu/shaders/glsl/fn/source/tgfx_tiled_read.inc).
/// Consumed by GLSLTiledTextureEffect.
struct TiledReadOp {
#define TGFX_TILEDREAD_INPUTS(X) \
  X(Texture2D, tex)              \
  X(Float2, texCoord)            \
  X(Float4, subset)              \
  X(Float4, clampRect)           \
  X(Float2, dimensions)          \
  X(Float4, strictSubset)        \
  X(Int1, modeX)                 \
  X(Int1, modeY)                 \
  X(Int1, clampX)                \
  X(Int1, clampY)                \
  X(Int1, repeatX)               \
  X(Int1, repeatY)               \
  X(Int1, borderLinearX)         \
  X(Int1, borderLinearY)         \
  X(Int1, borderNearestX)        \
  X(Int1, borderNearestY)        \
  X(Int1, hasDimensions)         \
  X(Int1, hasStrict)

  TGFX_OP_DEFINE(TGFX_TILEDREAD_INPUTS, Float4, TiledRead, "tgfxTiledRead",
                 "fn/source/tgfx_tiled_read.inc")
};
#undef TGFX_TILEDREAD_INPUTS

}  // namespace tgfx
