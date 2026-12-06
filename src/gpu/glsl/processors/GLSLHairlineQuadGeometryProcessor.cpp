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

#include "GLSLHairlineQuadGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"
#include "tgfx/core/Color.h"

namespace tgfx {

PlacementPtr<HairlineQuadGeometryProcessor> HairlineQuadGeometryProcessor::Make(
    BlockAllocator* allocator, const PMColor& color, const Matrix& viewMatrix,
    std::optional<Matrix> uvMatrix, float coverage, AAType aaType) {
  return allocator->make<GLSLHairlineQuadGeometryProcessor>(color, viewMatrix, uvMatrix, coverage,
                                                            aaType);
}

GLSLHairlineQuadGeometryProcessor::GLSLHairlineQuadGeometryProcessor(const PMColor& color,
                                                                     const Matrix& viewMatrix,
                                                                     std::optional<Matrix> uvMatrix,
                                                                     float coverage, AAType aaType)
    : HairlineQuadGeometryProcessor(color, viewMatrix, uvMatrix, coverage, aaType) {
}

void GLSLHairlineQuadGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  auto vertexParams = FVertexParameters::declare(args.irBuilder);
  auto fragmentParams = FFragmentParameters::declare(args.irBuilder);
  const auto matrixUniform = vertexParams.Matrix.id();
  const auto colorUniform = fragmentParams.Color.id();
  auto edgeVarying = varyingHandler->addVarying("HairQuadEdge", SLType::Float4);
  // The coverage scale registers before the transform walk, the same position the retired
  // EnsureUniforms call held, so the uniform block order stays put.
  const auto coverageScaleValue = fragmentParams.coverageScale;
  const std::string positionName = "transformedPosition";
  emitTransforms(args, varyingHandler, ShaderVar(positionName, SLType::Float2));

  // The IR route: the transformed position, the edge varying and the coverage call as SSA values.
  {

    auto ir = args.irBuilder;
    emitVaryingIR(args, edgeVarying, ShaderVar(hairQuadEdge));
    emitPositionTransformIR(ir, position.name(), SLType::Float2, matrixUniform);
    args.emit.toFragment();
    args.emit.outColor(Value<Float4>::Make(args.emit.ir, colorUniform));
    const auto edgeValue = edgeVarying.value();
    const auto coverageResult =
        HairlineQuadCoverageOp::Emit(ir, Value<Float4>::Make(ir, edgeValue), coverageScaleValue,
                                     aaType == AAType::Coverage ? 1 : 0)
            .id();
    args.emit.outCoverage(Value<Float1>::Make(args.emit.ir, coverageResult));
  }
}

void GLSLHairlineQuadGeometryProcessor::setData(UniformData* vertexUniformData,
                                                UniformData* fragmentUniformData,
                                                FPCoordTransformIter* transformIter) const {
  if (uvMatrix.has_value()) {
    setTransformDataHelper(*uvMatrix, vertexUniformData, transformIter);
  }
  FFragmentParameters fragmentParams = {};
  fragmentParams.Color = {color.red, color.green, color.blue, color.alpha};
  fragmentParams.coverageScale = coverage;
  fragmentParams.upload(fragmentUniformData);
  FVertexParameters vertexParams = {};
  vertexParams.Matrix = viewMatrix;
  vertexParams.upload(vertexUniformData);
}

}  // namespace tgfx
