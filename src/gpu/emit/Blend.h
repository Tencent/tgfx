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

#include "GeneratedOps.gen.h"
#include "tgfx/core/BlendMode.h"

namespace tgfx {

// Both inputs are premultiplied. Coverage and hardware coefficients belong to the caller.
inline Value<Float4> EmitBlend(const ShaderCtx& ctx, BlendMode blendMode, Value<Float4> src,
                               Value<Float4> dst) {
  switch (blendMode) {
    case BlendMode::Clear:
      return ops::XpBlendClear(ctx, src, dst);
    case BlendMode::Src:
      return ops::XpBlendSrc(ctx, src, dst);
    case BlendMode::Dst:
      return ops::XpBlendDst(ctx, src, dst);
    case BlendMode::SrcOver:
      return ops::XpBlendSrcOver(ctx, src, dst);
    case BlendMode::DstOver:
      return ops::XpBlendDstOver(ctx, src, dst);
    case BlendMode::SrcIn:
      return ops::XpBlendSrcIn(ctx, src, dst);
    case BlendMode::DstIn:
      return ops::XpBlendDstIn(ctx, src, dst);
    case BlendMode::SrcOut:
      return ops::XpBlendSrcOut(ctx, src, dst);
    case BlendMode::DstOut:
      return ops::XpBlendDstOut(ctx, src, dst);
    case BlendMode::SrcATop:
      return ops::XpBlendSrcATop(ctx, src, dst);
    case BlendMode::DstATop:
      return ops::XpBlendDstATop(ctx, src, dst);
    case BlendMode::Xor:
      return ops::XpBlendXor(ctx, src, dst);
    case BlendMode::PlusLighter:
      return ops::XpBlendPlusLighter(ctx, src, dst);
    case BlendMode::Modulate:
      return ops::XpBlendModulate(ctx, src, dst);
    case BlendMode::Screen:
      return ops::XpBlendScreen(ctx, src, dst);
    case BlendMode::Overlay:
      return ops::XpBlendOverlay(ctx, src, dst);
    case BlendMode::Darken:
      return ops::XpBlendDarken(ctx, src, dst);
    case BlendMode::Lighten:
      return ops::XpBlendLighten(ctx, src, dst);
    case BlendMode::ColorDodge:
      return ops::XpBlendColorDodge(ctx, src, dst);
    case BlendMode::ColorBurn:
      return ops::XpBlendColorBurn(ctx, src, dst);
    case BlendMode::HardLight:
      return ops::XpBlendHardLight(ctx, src, dst);
    case BlendMode::SoftLight:
      return ops::XpBlendSoftLight(ctx, src, dst);
    case BlendMode::Difference:
      return ops::XpBlendDifference(ctx, src, dst);
    case BlendMode::Exclusion:
      return ops::XpBlendExclusion(ctx, src, dst);
    case BlendMode::Multiply:
      return ops::XpBlendMultiply(ctx, src, dst);
    case BlendMode::Hue:
      return ops::XpBlendHue(ctx, src, dst);
    case BlendMode::Saturation:
      return ops::XpBlendSaturation(ctx, src, dst);
    case BlendMode::Color:
      return ops::XpBlendColor(ctx, src, dst);
    case BlendMode::Luminosity:
      return ops::XpBlendLuminosity(ctx, src, dst);
    case BlendMode::PlusDarker:
      return ops::XpBlendPlusDarker(ctx, src, dst);
  }
  ctx.fail("unknown blend mode");
  return {};
}

}  // namespace tgfx
