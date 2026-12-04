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

/// The C++ declaration of the rounded-rect signed distance for the inner shadow mask
/// (src/gpu/shaders/glsl/fn/effects/shape_mask_rrect_sdf.inc):
///   float shapeMaskRRectSDF(p, halfSize, corner)
/// Consumed by GLSLRRectInnerShadowFragmentProcessor.
struct ShapeMaskRRectSDFOp {
#define TGFX_SHAPEMASKRRECTSDF_INPUTS(X) \
  X(Float2, p)                           \
  X(Float2, halfSize)                    \
  X(Float2, corner)

  TGFX_OP_DEFINE(TGFX_SHAPEMASKRRECTSDF_INPUTS, Float1, ShapeMaskRRectSDF, "shapeMaskRRectSDF",
                 "fn/effects/shape_mask_rrect_sdf.inc")
};
#undef TGFX_SHAPEMASKRRECTSDF_INPUTS

}  // namespace tgfx
