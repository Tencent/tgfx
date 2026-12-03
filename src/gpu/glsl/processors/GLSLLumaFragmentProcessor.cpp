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

#include "GLSLLumaFragmentProcessor.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"
#include "gpu/ops/LumaOp.h"

namespace tgfx {
PlacementPtr<FragmentProcessor> LumaFragmentProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<ColorSpace> colorSpace) {
  return allocator->make<GLSLLumaFragmentProcessor>(std::move(colorSpace));
}

void GLSLLumaFragmentProcessor::emitCode(EmitArgs& args) const {
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  const auto result =
      LumaOp::Emit(args.irBuilder, Value<Float4>::Make(args.irBuilder, args.inputValue),
                   FragmentUniform<Float1>(args.irBuilder, LumaOp::kr),
                   FragmentUniform<Float1>(args.irBuilder, LumaOp::kg),
                   FragmentUniform<Float1>(args.irBuilder, LumaOp::kb));
  args.irBuilder->StoreOutput(args.outputValue, result.id());
}

void GLSLLumaFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                          UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(LumaOp::kr, _lumaFactor.kr);
  fragmentUniformData->setData(LumaOp::kg, _lumaFactor.kg);
  fragmentUniformData->setData(LumaOp::kb, _lumaFactor.kb);
}

}  // namespace tgfx
