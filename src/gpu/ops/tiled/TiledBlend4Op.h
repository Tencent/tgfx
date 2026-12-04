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

/// The C++ declaration of the four-tap tiled blend of already sampled colors
/// (src/gpu/shaders/glsl/fn/source/tgfx_tiled_blend4.inc).
struct TiledBlend4Op {
#define TGFX_TILEDBLEND4_INPUTS(X) \
  X(Float4, read00) \
  X(Float4, read10) \
  X(Float4, read01) \
  X(Float4, read11) \
  X(Float1, weightX) \
  X(Float1, weightY)

  TGFX_OP_DEFINE(TGFX_TILEDBLEND4_INPUTS, Float4, TiledBlend4, "tgfxTiledBlend4",
                 "fn/source/tgfx_tiled_blend4.inc")
};
#undef TGFX_TILEDBLEND4_INPUTS

}  // namespace tgfx
