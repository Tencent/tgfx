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

#include "ConicGradientLayout.h"
#include "GeneratedOps.gen.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {

PlacementPtr<ConicGradientLayout> ConicGradientLayout::Make(BlockAllocator* allocator,
                                                            Matrix matrix, float bias,
                                                            float scale) {
  return allocator->make<ConicGradientLayout>(matrix, bias, scale);
}

void ConicGradientLayout::emitCode(EmitArgs& args) const {
  // The IR route: the angle position through the shared function, splatted to vec4.
  auto& ctx = args.ctx;
  const auto coord = ctx.perspCoord(0);
  auto p = FParameters::declare(ctx.ir);
  const auto t = ConicGradientOp::Emit(ctx, coord, p.bias, p.scale);
  const auto one = Float(ctx.ir, 1.0f);
  const auto zero = Float(ctx.ir, 0.0f);
  ctx.out(ctx.construct<Float4>(t, one, zero, zero));
}

void ConicGradientLayout::onSetData(UniformData* /*vertexUniformData*/,
                                    UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.bias = bias;
  p.scale = scale;
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
