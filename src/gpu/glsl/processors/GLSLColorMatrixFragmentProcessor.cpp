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

#include "GLSLColorMatrixFragmentProcessor.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"
#include "gpu/ops/ColorMatrixOp.h"

namespace tgfx {
PlacementPtr<ColorMatrixFragmentProcessor> ColorMatrixFragmentProcessor::Make(
    BlockAllocator* allocator, const std::array<float, 20>& matrix) {
  return allocator->make<GLSLColorMatrixFragmentProcessor>(matrix);
}

GLSLColorMatrixFragmentProcessor::GLSLColorMatrixFragmentProcessor(
    const std::array<float, 20>& matrix)
    : ColorMatrixFragmentProcessor(matrix) {
}

void GLSLColorMatrixFragmentProcessor::emitCode(EmitArgs& args) const {
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  const auto result =
      ColorMatrixOp::Emit(args.irBuilder, Value<Float4>::Make(args.irBuilder, args.inputValue),
                          FragmentUniform<Float4x4>(args.irBuilder, ColorMatrixOp::matrix),
                          FragmentUniform<Float4>(args.irBuilder, ColorMatrixOp::vector));
  args.irBuilder->StoreOutput(args.outputValue, result.id());
}

void GLSLColorMatrixFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                 UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(ColorMatrixOp::matrix, std::array<float, 16>{
                                                          matrix[0],
                                                          matrix[5],
                                                          matrix[10],
                                                          matrix[15],
                                                          matrix[1],
                                                          matrix[6],
                                                          matrix[11],
                                                          matrix[16],
                                                          matrix[2],
                                                          matrix[7],
                                                          matrix[12],
                                                          matrix[17],
                                                          matrix[3],
                                                          matrix[8],
                                                          matrix[13],
                                                          matrix[18],
                                                      });
  fragmentUniformData->setData("vector",
                               std::array<float, 4>{matrix[4], matrix[9], matrix[14], matrix[19]});
}
}  // namespace tgfx
