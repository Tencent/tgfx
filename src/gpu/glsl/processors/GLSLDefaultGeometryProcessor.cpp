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

#include "GLSLDefaultGeometryProcessor.h"
#include "GeneratedProcessorUniforms.h"
#include "gpu/ir/ProgramIREmit.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {
PlacementPtr<DefaultGeometryProcessor> DefaultGeometryProcessor::Make(BlockAllocator* allocator,
                                                                      PMColor color, int width,
                                                                      int height, AAType aa,
                                                                      const Matrix& viewMatrix,
                                                                      const Matrix& uvMatrix) {
  return allocator->make<GLSLDefaultGeometryProcessor>(color, width, height, aa, viewMatrix,
                                                       uvMatrix);
}

GLSLDefaultGeometryProcessor::GLSLDefaultGeometryProcessor(PMColor color, int width, int height,
                                                           AAType aa, const Matrix& viewMatrix,
                                                           const Matrix& uvMatrix)
    : DefaultGeometryProcessor(color, width, height, aa, viewMatrix, uvMatrix) {
}

void GLSLDefaultGeometryProcessor::emitCode(EmitArgs& args) const {
  auto vertBuilder = args.vertBuilder;
  auto varyingHandler = args.varyingHandler;
  auto uniformHandler = args.uniformHandler;

  DefaultGeometryUniformIds uniformIds = {};
  if (args.irBuilder != nullptr) {
    // The declaration order (Matrix, then Color below) matches the addUniform calls this replaces,
    // so the std140 offsets the program prints stay byte-identical.
    uniformIds = DeclareDefaultGeometryUniforms(args.irBuilder);
    emitPositionTransformIR(args.irBuilder, position.name(), SLType::Float2, uniformIds.matrix);
  }

  emitTransforms(args, vertBuilder, varyingHandler, uniformHandler, ShaderVar(position));

  if (aa == AAType::Coverage) {
    auto coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
    if (args.irBuilder != nullptr) {
      const auto coverageVarying =
          args.irBuilder->AddVarying({coverageVar.name(), coverageVar.type(), Precision::High, 0});
      const auto coverageValue = args.irBuilder->InternValue(
          coverage.name(), SLType::Float, Precision::High, IRValueKind::Attribute);
      args.irBuilder->StoreVarying({coverageVarying, ""}, coverageValue);
      args.irBuilder->SetStage(ShaderStage::Fragment);
      const auto coverageInput = coverageVar.value();
      const auto coverage4 = args.irBuilder->CreateConstruct(
          SLType::Float4, {coverageInput, coverageInput, coverageInput, coverageInput});
      const auto coverageOutput = args.irBuilder->CreateValue(
          SLType::Float4, Precision::High, IRValueKind::Local, args.outputCoverage);
      args.outputCoverageValue = coverageOutput;
      args.irBuilder->Assign({coverageOutput, ""}, coverage4);
    }
  } else {
    if (args.irBuilder != nullptr) {
      args.irBuilder->SetStage(ShaderStage::Fragment);
      const auto one = args.irBuilder->CreateConstant(1.0f);
      const auto coverage4 = args.irBuilder->CreateConstruct(SLType::Float4, {one, one, one, one});
      const auto coverageOutput = args.irBuilder->CreateValue(
          SLType::Float4, Precision::High, IRValueKind::Local, args.outputCoverage);
      args.outputCoverageValue = coverageOutput;
      args.irBuilder->Assign({coverageOutput, ""}, coverage4);
    }
  }

  if (args.irBuilder != nullptr) {
    args.irBuilder->SetStage(ShaderStage::Fragment);
    const auto colorOutput = args.outputColorValue = args.irBuilder->InternValue(args.outputColor, SLType::Float4,
                                                         Precision::High, IRValueKind::Local);
    args.irBuilder->StoreOutput(colorOutput, uniformIds.color);
  }

}

void GLSLDefaultGeometryProcessor::setData(UniformData* vertexUniformData,
                                           UniformData* fragmentUniformData,
                                           FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix, vertexUniformData, transformIter);
  DefaultGeometryFragmentUniforms fragmentUniforms = {};
  fragmentUniforms.color = {color.red, color.green, color.blue, color.alpha};
  fragmentUniforms.upload(fragmentUniformData);
  DefaultGeometryVertexUniforms vertexUniforms = {};
  vertexUniforms.matrix = viewMatrix;
  vertexUniforms.upload(vertexUniformData);
}
}  // namespace tgfx
