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

/// The C++ declaration of the luma operator
/// (src/gpu/shaders/glsl/fn/ops/luma.inc):
///   vec4 pmApplyLuma(vec4 color, float kr, float kg, float kb)
/// Consumed by GLSLLumaFragmentProcessor; the three factors come from its onSetData uploads.
struct LumaOp {
#define TGFX_LUMA_INPUTS(X) \
  X(Float4, color)          \
  X(Float1, kr)             \
  X(Float1, kg)             \
  X(Float1, kb)

  TGFX_OP_DEFINE(TGFX_LUMA_INPUTS, Float4, Luma, "pmApplyLuma", "fn/ops/luma.inc")
};
#undef TGFX_LUMA_INPUTS

}  // namespace tgfx
