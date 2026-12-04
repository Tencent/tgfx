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

/// The C++ declaration of the UDF tent blur kernel
/// (src/gpu/shaders/glsl/fn/effects/tgxx_glass_udf_tent_blur.inc):
///   vec4 tgxxGlassUDFTentBlur(sourceSampler, texCoord, Radius, Step, maxRadius, refractionPacked, edgeLight, tiledSource, tiledModeX, tiledModeY, tiledSubset, tiledClamp, tiledDimension, seamBlend, borderPass)
/// Consumed by GlassUDFTentBlurFragmentProcessor.
struct GlassUDFTentBlurOp {
#define TGFX_GLASSUDFTENTBLUR_INPUTS(X) \
  X(Texture2D, sourceSampler)           \
  X(Float2, texCoord)                   \
  X(Float1, Radius)                     \
  X(Float2, Step)                       \
  X(Int1, maxRadius)                    \
  X(Int1, refractionPacked)             \
  X(Int1, edgeLight)                    \
  X(Int1, tiledSource)                  \
  X(Int1, tiledModeX)                   \
  X(Int1, tiledModeY)                   \
  X(Float4, tiledSubset)                \
  X(Float4, tiledClamp)                 \
  X(Float2, tiledDimension)             \
  X(Int1, seamBlend)                    \
  X(Int1, borderPass)

  TGFX_OP_DEFINE(TGFX_GLASSUDFTENTBLUR_INPUTS, Float4, GlassUDFTentBlur, "tgxxGlassUDFTentBlur",
                 "fn/effects/tgxx_glass_udf_tent_blur.inc")
};
#undef TGFX_GLASSUDFTENTBLUR_INPUTS

}  // namespace tgfx
