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

/// The C++ declaration of the elliptical shape-SDF shader
/// (src/gpu/shaders/glsl/fn/effects/tgxx_glass_sdf_ellipse.inc):
///   vec4 tgxxGlassSFDEllipse(inputColor, GlassShapeP0, GlassShapeP1, GlassLightDir, edgeOn)
/// Consumed by GLSLGlassSDFGeometryFragmentProcessor.
struct GlassSFDEllipseOp {
#define TGFX_GLASSSFDELLIPSE_INPUTS(X) \
  X(Float4, inputColor)                \
  X(Float4, GlassShapeP0)              \
  X(Float4, GlassShapeP1)              \
  X(Float2, GlassLightDir)             \
  X(Int1, edgeOn)

  TGFX_OP_DEFINE(TGFX_GLASSSFDELLIPSE_INPUTS, Float4, GlassSFDEllipse, "tgxxGlassSFDEllipse",
                 "fn/effects/tgxx_glass_sdf_ellipse.inc")
};
#undef TGFX_GLASSSFDELLIPSE_INPUTS

}  // namespace tgfx
