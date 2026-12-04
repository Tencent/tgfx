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

/// The C++ declaration of the two-tap mipmap read for rectangle textures
/// (src/gpu/shaders/glsl/fn/source/tgfx_tiled_sample2_rect.inc).
struct TiledSample2RectOp {
#define TGFX_TILEDSAMPLE2RECT_INPUTS(X) \
  X(Texture2DRect, tex)                 \
  X(Float2, coord0)                     \
  X(Float2, coord1)                     \
  X(Float1, weight)

  TGFX_OP_DEFINE(TGFX_TILEDSAMPLE2RECT_INPUTS, Float4, TiledSample2Rect, "tgfxTiledSample2Rect",
                 "fn/source/tgfx_tiled_sample2_rect.inc")
};
#undef TGFX_TILEDSAMPLE2RECT_INPUTS

}  // namespace tgfx
