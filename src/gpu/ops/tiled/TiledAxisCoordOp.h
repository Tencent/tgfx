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

/// The C++ declaration of the per-axis tiled coordinate map
/// (src/gpu/shaders/glsl/fn/source/tgfx_tiled_axis_coord.inc).
struct TiledAxisCoordOp {
#define TGFX_TILEDAXISCOORD_INPUTS(X) \
  X(Float1, coord)                    \
  X(Float1, lo)                       \
  X(Float1, hi)                       \
  X(Int1, mode)

  TGFX_OP_DEFINE(TGFX_TILEDAXISCOORD_INPUTS, Float4, TiledAxisCoord, "tgfxTiledAxisCoord",
                 "fn/source/tgfx_tiled_axis_coord.inc")
};
#undef TGFX_TILEDAXISCOORD_INPUTS

}  // namespace tgfx
