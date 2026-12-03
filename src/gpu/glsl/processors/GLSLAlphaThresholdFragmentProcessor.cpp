/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "GLSLAlphaThresholdFragmentProcessor.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"
#include "gpu/ops/AlphaThresholdOp.h"

namespace tgfx {
PlacementPtr<AlphaThresholdFragmentProcessor> AlphaThresholdFragmentProcessor::Make(
    BlockAllocator* allocator, float threshold) {
  return allocator->make<GLSLAlphaThresholdFragmentProcessor>(threshold);
}

void GLSLAlphaThresholdFragmentProcessor::emitCode(EmitArgs& args) const {
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  const auto result =
      AlphaThresholdOp::Emit(args.irBuilder, Value<Float4>::Make(args.irBuilder, args.inputValue),
                             FragmentUniform<Float1>(args.irBuilder, AlphaThresholdOp::threshold));
  args.irBuilder->StoreOutput(args.outputValue, result.id());
}

void GLSLAlphaThresholdFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                    UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(AlphaThresholdOp::threshold, threshold);
}

}  // namespace tgfx
