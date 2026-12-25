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

#include "StencilCoverStencilPassGeometryProcessor.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {

StencilCoverStencilPassGeometryProcessor::StencilCoverStencilPassGeometryProcessor(
    const Matrix& viewMatrix)
    : GeometryProcessor(ClassID()), viewMatrix(viewMatrix) {
  position = {"aPosition", VertexFormat::Float2};
  klm = {"aKLM", VertexFormat::Float3};
  setVertexAttributes({&position, &klm});
}

PlacementPtr<StencilCoverStencilPassGeometryProcessor>
StencilCoverStencilPassGeometryProcessor::Make(BlockAllocator* allocator,
                                               const Matrix& viewMatrix) {
  return allocator->make<StencilCoverStencilPassGeometryProcessor>(viewMatrix);
}

GeometryProcessor::Result StencilCoverStencilPassGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;
  // The Loop-Blinn test and the placeholder colour output are documented on the base class; this
  // body emits the vertex transform and KLM varying, then the fragment-side discard and outputs.
  auto p = FVertexParameters::declare(ctx);
  ctx.transformedPosition(p.Matrix, ctx.coordAttribute(ShaderVar(position)));
  const auto klmVarying = ctx.varying<Float3>("KLM", ShaderVar(klm));

  // The Loop-Blinn quadratic test runs in the fragment stage: k*k-l > 0 is the convex exterior
  // side, which must not toggle stencil. The colour and coverage are placeholders because the
  // owning pipeline disables colour writes.
  ctx.toFragment();
  const auto k = klmVarying.x();
  const auto l = klmVarying.y();
  ctx.discardWhen(GreaterThanZero(k * k - l));
  result.color = ctx.zero();
  result.coverage = ctx.one();

  return result;
}

void StencilCoverStencilPassGeometryProcessor::setData(UniformData* vertexUniformData, UniformData*,
                                                       FPCoordTransformIter*) const {
  FVertexParameters p = {};
  p.Matrix = viewMatrix;
  p.upload(vertexUniformData);
}

}  // namespace tgfx
