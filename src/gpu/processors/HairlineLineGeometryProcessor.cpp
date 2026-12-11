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
  setVertexAttributes({&position, &edgeDistance});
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

GeometryProcessor::Result HairlineLineGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  auto vertexParams = FVertexParameters::declare(ctx);
  auto fragmentParams = FFragmentParameters::declare(ctx);
  auto edge = ctx.varying<Float1>("EdgeDistance", ShaderVar(edgeDistance));
  emitTransforms(args, ctx.coordAttribute(ShaderVar(position)));
  ctx.transformedPosition(vertexParams.Matrix, ctx.coordAttribute(ShaderVar(position)));
  ctx.toFragment();
  result.color = fragmentParams.Color;
  // The text route appends the threshold only for the non-coverage form, so each form is its own
  // operator.
  result.coverage = args.ctx.splatCoverage(
      aaType == AAType::Coverage
          ? HairlineLineCoverageAAOp::Emit(ctx, edge, fragmentParams.coverageScale)
          : HairlineLineCoverageNonAAOp::Emit(ctx, edge, fragmentParams.coverageScale));

  return result;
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
