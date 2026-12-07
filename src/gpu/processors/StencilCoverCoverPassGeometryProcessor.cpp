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
#include "gpu/emit/UniformStruct.h"

namespace tgfx {

namespace {

TGFX_VERTEX_UNIFORM_STRUCT(FVertexParameters, (Float3x3, Matrix))

TGFX_UNIFORM_STRUCT(FFragmentParameters, (Float4, Color))

}  // namespace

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

void StencilCoverCoverPassGeometryProcessor::emitCode(EmitArgs& args) const {
  // Cover pass: forward the device-bounds quad position through the view matrix, emit the uv
  // coordinates for any upstream FP (shader / colour filter / mask filter) supplied by the
  // draw op, and write the brush colour as the fragment output. Upstream FPs in the chain run
  // before this processor and composite against outputColor via the standard ProgramBuilder
  // wiring — when there are no FPs, the brush colour is the final colour.
  auto varyingHandler = args.varyingHandler;

  auto vertexParams = FVertexParameters::declare(args.irBuilder);
  const ValueID matrixUniform = vertexParams.Matrix.id();

  emitTransforms(args, varyingHandler, ShaderVar(position));

  // Brush colour uniform — matches DefaultGeometryProcessor. Without this uniform the
  // cover pass would emit a hard-coded colour (white) and silently ignore the brush.
  auto fragmentParams = FFragmentParameters::declare(args.irBuilder);
  const ValueID colorUniform = fragmentParams.Color.id();

  // The IR route: the transformed position, the constant coverage and the brush colour as SSA
  // values, so the SPIR-V path serves this geometry without the text emission.
  {

    auto ir = args.irBuilder;
    emitPositionTransformIR(ir, position.name(), SLType::Float2, matrixUniform);
    const auto one = ir->CreateConstant(1.0f);
    args.emit.toFragment();
    args.emit.outColor(Value<Float4>::Make(args.emit.ir, colorUniform));
    args.emit.outCoverage(Value<Float1>::Make(args.emit.ir, one));
  }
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
