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
#include "GeneratedOperators.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"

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
  const auto krValue = args.irBuilder->AddOpUniform("kr", SLType::Float, ShaderStage::Fragment);
  const auto kgValue = args.irBuilder->AddOpUniform("kg", SLType::Float, ShaderStage::Fragment);
  const auto kbValue = args.irBuilder->AddOpUniform("kb", SLType::Float, ShaderStage::Fragment);
  const auto result = LumaOp::Emit(args.irBuilder, args.inputValue, krValue, kgValue, kbValue);
  args.irBuilder->StoreOutput(args.outputValue, result);
}

void GLSLLumaFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                          UniformData* fragmentUniformData) const {
  fragmentUniformData->setData("kr", _lumaFactor.kr);
  fragmentUniformData->setData("kg", _lumaFactor.kg);
  fragmentUniformData->setData("kb", _lumaFactor.kb);
}

}  // namespace tgfx
