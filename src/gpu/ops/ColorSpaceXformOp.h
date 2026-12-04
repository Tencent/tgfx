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

/// The C++ declaration of the color space transform
/// (src/gpu/shaders/glsl/fn/source/tgfx_color_space_xform.inc).
struct ColorSpaceXformOp {
#define TGFX_COLORSPACEXFORM_INPUTS(X) \
  X(Float4, color)                     \
  X(Int1, flags)                       \
  X(Float4, srcTF0)                    \
  X(Float4, srcTF1)                    \
  X(Int1, srcTFType)                   \
  X(Float4, srcOOTF)                   \
  X(Float3x3, colorXform)              \
  X(Float4, dstOOTF)                   \
  X(Float4, dstTF0)                    \
  X(Float4, dstTF1)                    \
  X(Int1, dstTFType)

  TGFX_OP_DEFINE(TGFX_COLORSPACEXFORM_INPUTS, Float4, ColorSpaceXform, "tgfxColorSpaceXform",
                 "fn/source/tgfx_color_space_xform.inc")
};
#undef TGFX_COLORSPACEXFORM_INPUTS

}  // namespace tgfx
