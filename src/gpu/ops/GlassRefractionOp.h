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

/// The C++ declaration of the glass refraction kernel
/// (src/gpu/shaders/glsl/fn/effects/tgxx_glass_refraction.inc):
///   vec4 tgxxGlassRefraction(sourceSampler, texCoord, geometry, GlassOpticsP0, GlassOpticsP1, GlassOpticsP2, GlassOpticsP3, udfShape, dispersionOn, lightingOn)
/// Consumed by GLSLGlassRefractionFragmentProcessor.
struct GlassRefractionOp {
#define TGFX_GLASSREFRACTION_INPUTS(X) \
  X(Texture2D, sourceSampler)          \
  X(Float2, texCoord)                  \
  X(Float4, geometry)                  \
  X(Float4, GlassOpticsP0)             \
  X(Float4, GlassOpticsP1)             \
  X(Float4, GlassOpticsP2)             \
  X(Float4, GlassOpticsP3)             \
  X(Int1, udfShape)                    \
  X(Int1, dispersionOn)                \
  X(Int1, lightingOn)

  TGFX_OP_DEFINE(TGFX_GLASSREFRACTION_INPUTS, Float4, GlassRefraction, "tgxxGlassRefraction",
                 "fn/effects/tgxx_glass_refraction.inc")
};
#undef TGFX_GLASSREFRACTION_INPUTS

}  // namespace tgfx
