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

#include "GLSLStencilCoverStencilPassGeometryProcessor.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

PlacementPtr<StencilCoverStencilPassGeometryProcessor>
StencilCoverStencilPassGeometryProcessor::Make(BlockAllocator* allocator,
                                               const Matrix& viewMatrix) {
  return allocator->make<GLSLStencilCoverStencilPassGeometryProcessor>(viewMatrix);
}

GLSLStencilCoverStencilPassGeometryProcessor::GLSLStencilCoverStencilPassGeometryProcessor(
    const Matrix& viewMatrix)
    : StencilCoverStencilPassGeometryProcessor(viewMatrix) {
}

void GLSLStencilCoverStencilPassGeometryProcessor::emitCode(EmitArgs& args) const {
  // The Loop-Blinn test and the placeholder colour output are documented on the base class; this
  // body only emits the transform, the RTAdjust mapping and the KLM varying store.
  auto varyingHandler = args.varyingHandler;

  ValueID matrixUniform = INVALID_VALUE_ID;
  { matrixUniform = args.irBuilder->AddOpUniform(MATRIX, SLType::Float3x3, ShaderStage::Vertex); }
  // The view-matrix transform, the RTAdjust mapping and the KLM varying store are the vertex
  // stage's only statements; the cover pass re-shades whatever the stencil keeps.
  emitPositionTransformIR(args.irBuilder, position.name(), SLType::Float2, matrixUniform);
  auto klmVarying = varyingHandler->addVarying("KLM", SLType::Float3);
  emitVaryingIR(args, klmVarying, ShaderVar(klm));
}

void GLSLStencilCoverStencilPassGeometryProcessor::setData(UniformData* vertexUniformData,
                                                           UniformData*,
                                                           FPCoordTransformIter*) const {
  vertexUniformData->setData(MATRIX, viewMatrix);
}
}  // namespace tgfx
