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

/// The C++ declaration of the nearest border pass
/// (src/gpu/shaders/glsl/fn/source/tgfx_tiled_border_nearest.inc).
struct TiledBorderNearestOp {
#define TGFX_TILEDBORDERNEAREST_INPUTS(X) \
  X(Float4, color)                        \
  X(Float2, inCoord)                      \
  X(Float4, subset)                       \
  X(Int1, modeX)                          \
  X(Int1, modeY)

  TGFX_OP_DEFINE(TGFX_TILEDBORDERNEAREST_INPUTS, Float4, TiledBorderNearest,
                 "tgfxTiledBorderNearest", "fn/source/tgfx_tiled_border_nearest.inc")
};
#undef TGFX_TILEDBORDERNEAREST_INPUTS

}  // namespace tgfx
