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

/// The C++ declaration of the rounded shape-SDF shader
/// (src/gpu/shaders/glsl/fn/effects/tgxx_glass_sdf_rounded.inc):
///   vec4 tgxxGlassSDFRounded(inputColor, GlassShapeP0, GlassShapeP1, GlassLightDir, edgeOn)
/// Consumed by GLSLGlassSDFGeometryFragmentProcessor.
struct GlassSDFRoundedOp {
#define TGFX_GLASSSDFROUNDED_INPUTS(X) \
  X(Float4, inputColor)                \
  X(Float4, GlassShapeP0)              \
  X(Float4, GlassShapeP1)              \
  X(Float2, GlassLightDir)             \
  X(Int1, edgeOn)

  TGFX_OP_DEFINE(TGFX_GLASSSDFROUNDED_INPUTS, Float4, GlassSDFRounded, "tgxxGlassSDFRounded",
                 "fn/effects/tgxx_glass_sdf_rounded.inc")
};
#undef TGFX_GLASSSDFROUNDED_INPUTS

}  // namespace tgfx
