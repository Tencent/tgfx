/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "TextureGradientColorizer.h"

namespace tgfx {

PlacementPtr<TextureGradientColorizer> TextureGradientColorizer::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> gradient) {
  if (gradient == nullptr) {
    return nullptr;
  }
  return allocator->make<TextureGradientColorizer>(std::move(gradient));
}

void TextureGradientColorizer::emitCode(EmitArgs& args) const {
  // The IR route: the ramp coordinate from the input's x, a fixed half, one texture read.
  auto& ctx = args.ctx;
  const auto t = ctx.input().x();
  const auto half = Float(ctx.ir, 0.5f);
  const auto coord = ctx.construct<Float2>(t, half);
  ctx.out(ctx.read((*args.textureSamplers)[0], coord));
}

}  // namespace tgfx
