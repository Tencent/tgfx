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

#include "HairlineLineGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/AAType.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"
#include "tgfx/core/Color.h"

namespace tgfx {

HairlineLineGeometryProcessor::HairlineLineGeometryProcessor(const PMColor& color,
                                                             const Matrix& viewMatrix,
                                                             std::optional<Matrix> uvMatrix,
                                                             float coverage, AAType aaType)
    : GeometryProcessor(ClassID()), color(color), viewMatrix(viewMatrix), uvMatrix(uvMatrix),
      coverage(coverage), aaType(aaType) {
  position = {"aPosition", VertexFormat::Float2};
  edgeDistance = {"aEdgeDistance", VertexFormat::Float};
  setVertexAttributes(&position, 2);
}

void HairlineLineGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = aaType == AAType::Coverage ? 1 : 0;
  bytesKey->write(flags);
}

PlacementPtr<HairlineLineGeometryProcessor> HairlineLineGeometryProcessor::Make(
    BlockAllocator* allocator, const PMColor& color, const Matrix& viewMatrix,
    std::optional<Matrix> uvMatrix, float coverage, AAType aaType) {
  return allocator->make<HairlineLineGeometryProcessor>(color, viewMatrix, uvMatrix, coverage,
                                                        aaType);
}

void HairlineLineGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  auto vertexParams = FVertexParameters::declare(args.irBuilder);
  auto fragmentParams = FFragmentParameters::declare(args.irBuilder);
  const auto matrixUniform = vertexParams.Matrix.id();
  // The position's transform lives in the IR block below; the text path is gone.
  auto edgeVarying = varyingHandler->addVarying("EdgeDistance", SLType::Float);
  // The coverage scale registers before the transform walk, the same position the retired
  // EnsureUniforms call held, so the uniform block order stays put.
  const auto coverageScaleValue = fragmentParams.coverageScale;
  // The transforms read the untransformed position: the walk applies the matrix itself, so the
  // coordinate it publishes is the transformed one.
  emitTransforms(args, args.ctx.coordAttribute(ShaderVar(position)));

  // The IR route: the transformed position, the edge varying and the coverage call as SSA values.
  {

    auto ir = args.irBuilder;
    emitVaryingIR(args, edgeVarying, ShaderVar(edgeDistance));
    emitPositionTransformIR(ir, position.name(), SLType::Float2, matrixUniform);
    args.emit.toFragment();
    args.emit.outColor(fragmentParams.Color);
    const auto edgeValue = Value<Float1>::Make(ir, edgeVarying.value());
    args.emit.outCoverage(HairlineLineCoverageOp::Emit(ir, edgeValue, coverageScaleValue,
                                                       aaType == AAType::Coverage ? 1 : 0));
  }
}

void HairlineLineGeometryProcessor::setData(UniformData* vertexUniformData,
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
