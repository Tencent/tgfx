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

/// The C++ declaration of the alpha-only texture read modulation
/// (src/gpu/shaders/glsl/fn/source/tgfx_alpha_modulate.inc).
struct AlphaModulateOp {
#define TGXX_ALPHAMODULATE_INPUTS(X) \
  X(Float4, texel)                   \
  X(Float4, inputColor)

  TGFX_OP_DEFINE(TGXX_ALPHAMODULATE_INPUTS, Float4, AlphaModulate, "tgfxAlphaModulate",
                 "fn/source/tgfx_alpha_modulate.inc")
};
#undef TGXX_ALPHAMODULATE_INPUTS

}  // namespace tgfx
