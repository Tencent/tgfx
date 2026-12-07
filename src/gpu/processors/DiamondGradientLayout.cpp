/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "DiamondGradientLayout.h"
#include "GeneratedOps.gen.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {

PlacementPtr<DiamondGradientLayout> DiamondGradientLayout::Make(BlockAllocator* allocator,
                                                                Matrix matrix) {
  return allocator->make<DiamondGradientLayout>(matrix);
}

void DiamondGradientLayout::emitCode(EmitArgs& args) const {
  auto& ctx = args.ctx;
  // The IR route: the ramp position through the shared function, splatted to the layout's
  // vec4 form (t, 1, 0, 0).
  const auto t = DiamondGradientOp::Emit(ctx, ctx.perspCoord(0));
  const auto one = Float(ctx.ir, 1.0f);
  const auto zero = Float(ctx.ir, 0.0f);
  ctx.out(ctx.construct<Float4>(t, one, zero, zero));
}

}  // namespace tgfx
