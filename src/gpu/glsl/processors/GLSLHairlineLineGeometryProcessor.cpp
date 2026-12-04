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

#include "GLSLHairlineLineGeometryProcessor.h"
#include "gpu/AAType.h"
#include "gpu/VertexShaderBuilder.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/HairlineLineCoverageOp.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char MATRIX[] = "Matrix";
constexpr char COLOR[] = "Color";
}  // namespace


PlacementPtr<HairlineLineGeometryProcessor> HairlineLineGeometryProcessor::Make(
    BlockAllocator* allocator, const PMColor& color, const Matrix& viewMatrix,
    std::optional<Matrix> uvMatrix, float coverage, AAType aaType) {
  return allocator->make<GLSLHairlineLineGeometryProcessor>(color, viewMatrix, uvMatrix, coverage,
                                                            aaType);
}

GLSLHairlineLineGeometryProcessor::GLSLHairlineLineGeometryProcessor(const PMColor& color,
                                                                     const Matrix& viewMatrix,
                                                                     std::optional<Matrix> uvMatrix,
                                                                     float coverage, AAType aaType)
    : HairlineLineGeometryProcessor(color, viewMatrix, uvMatrix, coverage, aaType) {
}

void GLSLHairlineLineGeometryProcessor::emitCode(EmitArgs& args) const {
  auto vertBuilder = args.vertBuilder;
  auto varyingHandler = args.varyingHandler;

  const auto matrixUniform =
      args.irBuilder->AddOpUniform(MATRIX, SLType::Float3x3, ShaderStage::Vertex);
  const auto colorUniform = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);
  // The position's transform lives in the IR block below; the text path is gone.
  auto edgeVarying = varyingHandler->addVarying("EdgeDistance", SLType::Float);
  // The coverage scale registers before the transform walk, the same position the retired
  // EnsureUniforms call held, so the uniform block order stays put.
  const auto coverageScaleValue =
      FragmentUniform<Float1>(args.irBuilder, HairlineLineCoverageOp::coverageScale);
  const std::string positionName = "transformedPosition";
  emitTransforms(args, vertBuilder, varyingHandler, ShaderVar(positionName, SLType::Float2));

  // The IR route: the transformed position, the edge varying and the coverage call as SSA values.
  {

    auto ir = args.irBuilder;
    emitVaryingIR(args, edgeVarying, ShaderVar(edgeDistance));
    emitPositionTransformIR(ir, position.name(), SLType::Float2, matrixUniform);
    ir->SetStage(ShaderStage::Fragment);
    emitOutputColorIR(args, colorUniform);
    const auto edgeValue = edgeVarying.value();
    const auto coverageResult =
        HairlineLineCoverageOp::Emit(ir, Value<Float1>::Make(ir, edgeValue), coverageScaleValue,
                                     aaType == AAType::Coverage ? 1 : 0)
            .id();
    emitOutputCoverageIR(args, coverageResult, false);
  }
}

void GLSLHairlineLineGeometryProcessor::setData(UniformData* vertexUniformData,
                                                UniformData* fragmentUniformData,
                                                FPCoordTransformIter* transformIter) const {
  if (uvMatrix.has_value()) {
    setTransformDataHelper(*uvMatrix, vertexUniformData, transformIter);
  }
  fragmentUniformData->setData(
      COLOR, std::array<float, 4>{color.red, color.green, color.blue, color.alpha});
  vertexUniformData->setData(MATRIX, viewMatrix);
  fragmentUniformData->setData(HairlineLineCoverageOp::coverageScale, coverage);
}

}  // namespace tgfx
