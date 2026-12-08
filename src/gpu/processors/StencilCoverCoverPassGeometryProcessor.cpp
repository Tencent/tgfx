/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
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

#include "StencilCoverCoverPassGeometryProcessor.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

StencilCoverCoverPassGeometryProcessor::StencilCoverCoverPassGeometryProcessor(
    PMColor color, const Matrix& viewMatrix)
    : GeometryProcessor(ClassID()), color(color), viewMatrix(viewMatrix) {
  position = {"aPosition", VertexFormat::Float2};
  setVertexAttributes(&position, 1);
}

PlacementPtr<StencilCoverCoverPassGeometryProcessor> StencilCoverCoverPassGeometryProcessor::Make(
    BlockAllocator* allocator, PMColor color, const Matrix& viewMatrix) {
  return allocator->make<StencilCoverCoverPassGeometryProcessor>(color, viewMatrix);
}

GeometryProcessor::Result StencilCoverCoverPassGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;
  // Cover pass: forward the device-bounds quad position through the view matrix, emit the uv
  // coordinates for any upstream FP (shader / colour filter / mask filter) supplied by the
  // draw op, and write the brush colour as the fragment output. Upstream FPs in the chain run
  // before this processor and composite against outputColor via the standard ProgramBuilder
  // wiring — when there are no FPs, the brush colour is the final colour.
  auto vertexParams = FVertexParameters::declare(ctx);

  emitTransforms(args, ctx.coordAttribute(ShaderVar(position)));

  // Brush colour uniform — matches DefaultGeometryProcessor. Without this uniform the
  // cover pass would emit a hard-coded colour (white) and silently ignore the brush.
  auto fragmentParams = FFragmentParameters::declare(ctx);

  // The IR route: the transformed position, the constant coverage and the brush colour as SSA
  // values, so the SPIR-V path serves this geometry without the text emission.
  ctx.transformedPosition(vertexParams.Matrix, ctx.coordAttribute(ShaderVar(position)));
  ctx.toFragment();
  result.color = fragmentParams.Color;
  result.coverage = args.ctx.splatCoverage(ctx.constant(1.0f));

  return result;
}

void StencilCoverCoverPassGeometryProcessor::setData(UniformData* vertexUniformData,
                                                     UniformData* fragmentUniformData,
                                                     FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
  FVertexParameters vertexParams = {};
  vertexParams.Matrix = viewMatrix;
  vertexParams.upload(vertexUniformData);
  FFragmentParameters fragmentParams = {};
  fragmentParams.Color = {color.red, color.green, color.blue, color.alpha};
  fragmentParams.upload(fragmentUniformData);
}

}  // namespace tgfx
