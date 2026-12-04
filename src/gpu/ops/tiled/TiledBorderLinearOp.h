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

/// The C++ declaration of the linear border pass
/// (src/gpu/shaders/glsl/fn/source/tgfx_tiled_border_linear.inc).
struct TiledBorderLinearOp {
#define TGFX_TILEDBORDERLINEAR_INPUTS(X) \
  X(Float4, color)                       \
  X(Float1, errX)                        \
  X(Float1, errY)                        \
  X(Int1, onX)                           \
  X(Int1, onY)

  TGFX_OP_DEFINE(TGFX_TILEDBORDERLINEAR_INPUTS, Float4, TiledBorderLinear, "tgfxTiledBorderLinear",
                 "fn/source/tgfx_tiled_border_linear.inc")
};
#undef TGFX_TILEDBORDERLINEAR_INPUTS

}  // namespace tgfx
