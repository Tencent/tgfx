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

/// The C++ declaration of the YUV to RGB conversion
/// (src/gpu/shaders/glsl/fn/effects/yuv_to_rgb.inc).
struct YUVToRGBOp {
#define TGXX_YUVTORGB_INPUTS(X) \
  X(Float3, yuv)                \
  X(Float3x3, colorXform)       \
  X(Int1, limitedRange)         \
  X(Int1, hasAlpha)             \
  X(Float1, rawAlpha)

  TGFX_OP_DEFINE(TGXX_YUVTORGB_INPUTS, Float4, YUVToRGB, "tgfxYUVToRGB",
                 "fn/effects/yuv_to_rgb.inc")
};
#undef TGXX_YUVTORGB_INPUTS

}  // namespace tgfx
