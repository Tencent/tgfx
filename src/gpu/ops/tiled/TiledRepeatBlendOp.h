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
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the repeat seam blend
/// (src/gpu/shaders/glsl/fn/source/tgfx_tiled_repeat_blend.inc).
struct TiledRepeatBlendOp {
#define TGFX_TILEDREPEATBLEND_INPUTS(X) \
  X(Texture2D, tex)                     \
  X(Float4, color)                      \
  X(Float2, clampedCoord)               \
  X(Float2, repeatCoord)                \
  X(Float1, errX)                       \
  X(Float1, errY)                       \
  X(Int1, repeatX)                      \
  X(Int1, repeatY)

  TGFX_OP_DEFINE(TGFX_TILEDREPEATBLEND_INPUTS, Float4, TiledRepeatBlend, "tgfxTiledRepeatBlend",
                 "fn/source/tgfx_tiled_repeat_blend.inc")
};
#undef TGFX_TILEDREPEATBLEND_INPUTS

}  // namespace tgfx
