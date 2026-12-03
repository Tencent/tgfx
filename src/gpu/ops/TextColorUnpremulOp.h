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

/// The C++ declaration of the unpremultiplied text color read
/// (src/gpu/shaders/glsl/fn/source/tgfx_text_color_unpremul.inc):
///   vec4 tgfxTextColorUnpremul(vec4 texel)
/// Consumed by GLSLAtlasTextGeometryProcessor for the non-alpha atlas path.
struct TextColorUnpremulOp {
#define TGXX_TEXT_COLOR_INPUTS(X) X(Float4, texel)

  TGFX_OP_DEFINE(TGXX_TEXT_COLOR_INPUTS, Float4, TextColorUnpremul, "tgfxTextColorUnpremul",
                 "fn/source/tgfx_text_color_unpremul.inc")
};
#undef TGXX_TEXT_COLOR_INPUTS

}  // namespace tgfx
