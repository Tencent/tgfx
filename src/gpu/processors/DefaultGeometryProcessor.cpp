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

#include "DefaultGeometryProcessor.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

DefaultGeometryProcessor::DefaultGeometryProcessor(PMColor color, int width, int height, AAType aa,
                                                   const Matrix& viewMatrix, const Matrix& uvMatrix)
    : GeometryProcessor(ClassID()), color(color), width(width), height(height), aa(aa),
      viewMatrix(viewMatrix), uvMatrix(uvMatrix) {
  position = {"aPosition", VertexFormat::Float2};
  if (aa == AAType::Coverage) {
    coverage = {"inCoverage", VertexFormat::Float};
  }
  setVertexAttributes(&position, 2);
}

void DefaultGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = aa == AAType::Coverage ? 1 : 0;
  bytesKey->write(flags);
}

PlacementPtr<DefaultGeometryProcessor> DefaultGeometryProcessor::Make(BlockAllocator* allocator,
                                                                      PMColor color, int width,
                                                                      int height, AAType aa,
                                                                      const Matrix& viewMatrix,
                                                                      const Matrix& uvMatrix) {
  return allocator->make<DefaultGeometryProcessor>(color, width, height, aa, viewMatrix, uvMatrix);
}

void DefaultGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  // The declaration order (Matrix, then Color) keeps the uniform block layout the hand-written
  // registration produced.
  auto vertexParams = FVertexParameters::declare(args.irBuilder);
  auto fragmentParams = FFragmentParameters::declare(args.irBuilder);
  auto& ctx = args.ctx;
  ctx.transformedPosition(vertexParams.Matrix, ctx.coordAttribute(ShaderVar(position)));

  emitTransforms(args, ctx.coordAttribute(ShaderVar(position)));

  if (aa == AAType::Coverage) {
    auto coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
    ctx.varyingFrom(coverageVar, ShaderVar(coverage));
    ctx.toFragment();
    ctx.outCoverage(ctx.varyingValue(coverageVar));
  } else {
    ctx.toFragment();
    ctx.outCoverage(ctx.constant(1.0f));
  }

  ctx.toFragment();
  ctx.out(fragmentParams.Color);
}

void DefaultGeometryProcessor::setData(UniformData* vertexUniformData,
                                       UniformData* fragmentUniformData,
                                       FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix, vertexUniformData, transformIter);
  FFragmentParameters fragmentParams = {};
  fragmentParams.Color = {color.red, color.green, color.blue, color.alpha};
  fragmentParams.upload(fragmentUniformData);
  FVertexParameters vertexParams = {};
  vertexParams.Matrix = viewMatrix;
  vertexParams.upload(vertexUniformData);
}

}  // namespace tgfx
