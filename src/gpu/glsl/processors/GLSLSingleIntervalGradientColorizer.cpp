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

#include "GLSLSingleIntervalGradientColorizer.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"
#include "gpu/ops/SingleGradientColorOp.h"

namespace tgfx {
PlacementPtr<SingleIntervalGradientColorizer> SingleIntervalGradientColorizer::Make(
    BlockAllocator* allocator, Color start, Color end) {
  return allocator->make<GLSLSingleIntervalGradientColorizer>(start, end);
}

GLSLSingleIntervalGradientColorizer::GLSLSingleIntervalGradientColorizer(Color start, Color end)
    : SingleIntervalGradientColorizer(start, end) {
}

void GLSLSingleIntervalGradientColorizer::emitCode(EmitArgs& args) const {
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  const auto t =
      Value<Float1>::Make(args.irBuilder, args.irBuilder->CreateSwizzle(args.inputValue, "x"));
  const auto result = SingleGradientColorOp::Emit(
      args.irBuilder, t, FragmentUniform<Float4>(args.irBuilder, SingleGradientColorOp::start),
      FragmentUniform<Float4>(args.irBuilder, SingleGradientColorOp::end));
  args.irBuilder->StoreOutput(args.outputValue, result.id());
  if (result.id() == INVALID_VALUE_ID) {
    args.irBuilder->MarkFailed("the single-interval colorizer could not be emitted");
    return;
  }
}

void GLSLSingleIntervalGradientColorizer::onSetData(UniformData* /*vertexUniformData*/,
                                                    UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(
      SingleGradientColorOp::start,
      std::array<float, 4>{start.red, start.green, start.blue, start.alpha});
  fragmentUniformData->setData(SingleGradientColorOp::end,
                               std::array<float, 4>{end.red, end.green, end.blue, end.alpha});
}
}  // namespace tgfx
