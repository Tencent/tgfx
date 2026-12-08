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

#include "ShapeInstancedGeometryProcessor.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

ShapeInstancedGeometryProcessor::ShapeInstancedGeometryProcessor(int width, int height, AAType aa,
                                                                 bool hasColors,
                                                                 const Matrix& uvMatrix,
                                                                 const Matrix& viewMatrix)
    : GeometryProcessor(ClassID()), width(width), height(height), aa(aa), hasColors(hasColors),
      uvMatrix(uvMatrix), viewMatrix(viewMatrix) {
  position = {"aPosition", VertexFormat::Float2};
  if (aa == AAType::Coverage) {
    coverage = {"inCoverage", VertexFormat::Float};
  }
  setVertexAttributes(&position, 2);

  offset = {"aOffset", VertexFormat::Float2};
  if (hasColors) {
    instanceColor = {"aColor", VertexFormat::UByte4Normalized};
  }
  setInstanceAttributes(&offset, 2);
}

void ShapeInstancedGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = 0;
  if (hasColors) flags |= 1;
  if (aa == AAType::Coverage) flags |= 2;
  bytesKey->write(flags);
}

PlacementPtr<ShapeInstancedGeometryProcessor> ShapeInstancedGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, AAType aa, bool hasColors,
    const Matrix& uvMatrix, const Matrix& stateMatrix) {
  return allocator->make<ShapeInstancedGeometryProcessor>(width, height, aa, hasColors, uvMatrix,
                                                          stateMatrix);
}

GeometryProcessor::Result ShapeInstancedGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  // The two matrices register here in the declaration order the hand-written registration used.
  auto p = FVertexParameters::declare(ctx);

  // UV transforms use the unshifted local coords: the mask texture and shader patterns are
  // local-space, only the device position takes the offset. The transform walk reads the value
  // handed to it, so the local is declared here and passed rather than interned under a name.
  auto local = ctx.local<Float2>();
  local.assign((p.UVMatrix *
                ctx.construct<Float3>(ctx.coordAttribute(ShaderVar(position)), ctx.constant(1.0f)))
                   .xy());
  emitTransforms(args, local.read());

  const auto coverage = aa == AAType::Coverage
                            ? ctx.varying<Float1>("Coverage", ShaderVar(this->coverage))
                            : Value<Float1>();
  const auto color =
      hasColors ? ctx.varying<Float4>("InstanceColor", ShaderVar(instanceColor)) : Value<Float4>();
  // device position = viewMatrix * position + offset (the shared template).
  ctx.transformedPosition(p.ViewMatrix, ctx.coordAttribute(ShaderVar(position)),
                          ctx.coordAttribute(ShaderVar(offset)));
  ctx.toFragment();
  if (hasColors) {
    result.color = color;
  } else {
    const auto one = ctx.constant(1.0f);
    result.color = ctx.construct<Float4>(one, one, one, one);
  }
  result.coverage = args.ctx.splatCoverage(aa == AAType::Coverage ? coverage : ctx.constant(1.0f));

  return result;
}

void ShapeInstancedGeometryProcessor::setData(UniformData* vertexUniformData, UniformData*,
                                              FPCoordTransformIter* transformIter) const {
  FVertexParameters p = {};
  p.UVMatrix = uvMatrix;
  p.ViewMatrix = viewMatrix;
  p.upload(vertexUniformData);
  // For instanced rendering, emitTransforms uses local coords directly. The coord transform
  // matrices only need the FP's own transform since uvMatrix already recovers local coords.
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
}

}  // namespace tgfx
