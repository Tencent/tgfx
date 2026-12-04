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

/// The C++ declaration of the PlusLighter blend operator
/// (src/gpu/shaders/glsl/fn/xp/xpBlend_PlusLighter.inc):
///   vec4 xpBlend_PlusLighter(vec4 S, vec4 D, vec4 dstSrcAlpha, vec4 srcDstAlpha)
/// Consumed by the PorterDuff and xfermode processors.
struct XpBlendPlusLighterOp {
#define TGFX_XP_PLUSLIGHTER_INPUTS(X) \
  X(Float4, S)                        \
  X(Float4, D)                        \
  X(Float4, dstSrcAlpha)              \
  X(Float4, srcDstAlpha)

  TGFX_OP_DEFINE(TGFX_XP_PLUSLIGHTER_INPUTS, Float4, XpBlendPlusLighter, "xpBlend_PlusLighter",
                 "fn/xp/xpBlend_PlusLighter.inc")
};
#undef TGFX_XP_PLUSLIGHTER_INPUTS

}  // namespace tgfx
