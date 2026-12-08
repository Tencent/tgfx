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

#include "gpu/processors/ConstColorProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

void ConstColorProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(inputMode));
}

PlacementPtr<ConstColorProcessor> ConstColorProcessor::Make(BlockAllocator* allocator,
                                                            PMColor color, InputMode mode) {
  return allocator->make<ConstColorProcessor>(color, mode);
}

void ConstColorProcessor::emitCode(ShaderCtx& ctx) const {
  auto p = FParameters::declare(ctx);
  // The xfer's input is the stage's geometry color, which a draw that never set one leaves
  // invalid; the chain head is white. The mode is a build-time constant, so the shader carries
  // the one product this draw reads.
  const auto input = ctx.inputOrWhite();
  switch (inputMode) {
    case InputMode::Ignore:
      ctx.out(p.constColor);
      return;
    case InputMode::ModulateRGBA:
      ctx.out(p.constColor * input);
      return;
    case InputMode::ModulateA:
      ctx.out(p.constColor * input.a());
      return;
  }
}

void ConstColorProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                    UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.constColor = {color.red, color.green, color.blue, color.alpha};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
