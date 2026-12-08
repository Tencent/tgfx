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

#include "MeshGeometryProcessor.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

MeshGeometryProcessor::MeshGeometryProcessor(bool hasTexCoords, bool hasColors, bool hasCoverage,
                                             PMColor color, const Matrix& viewMatrix)
    : GeometryProcessor(ClassID()), hasTexCoords(hasTexCoords), hasColors(hasColors),
      hasCoverage(hasCoverage), commonColor(color), viewMatrix(viewMatrix) {
  position = {"aPosition", VertexFormat::Float2};
  if (hasTexCoords) {
    texCoord = {"aTexCoord", VertexFormat::Float2};
  }
  if (hasColors) {
    this->color = {"aColor", VertexFormat::UByte4Normalized};
  }
  if (hasCoverage) {
    coverage = {"aCoverage", VertexFormat::Float};
  }
  setVertexAttributes(&position, 4);
}

void MeshGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = 0;
  if (hasTexCoords) {
    flags |= 1;
  }
  if (hasColors) {
    flags |= 2;
  }
  if (hasCoverage) {
    flags |= 4;
  }
  bytesKey->write(flags);
}

PlacementPtr<MeshGeometryProcessor> MeshGeometryProcessor::Make(BlockAllocator* allocator,
                                                                bool hasTexCoords, bool hasColors,
                                                                bool hasCoverage, PMColor color,
                                                                const Matrix& viewMatrix) {
  return allocator->make<MeshGeometryProcessor>(hasTexCoords, hasColors, hasCoverage, color,
                                                viewMatrix);
}

GeometryProcessor::Result MeshGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  auto vertexParams = FVertexParameters::declare(ctx);
  // The position attribute is the coordinate source when the mesh carries no texture coordinates,
  // and it also places the vertex: read it once.
  const auto positionCoord = ctx.coordAttribute(ShaderVar(position));
  emitTransforms(args, hasTexCoords ? ctx.coordAttribute(ShaderVar(texCoord)) : positionCoord);
  // The texture coordinate varying feeds the chain downstream; this stage only stores it.
  if (hasTexCoords) {
    ctx.varying<Float2>("TexCoord", ShaderVar(this->texCoord));
  }
  const auto color = hasColors ? ctx.varying<Float4>(COLOR, ShaderVar(this->color))
                               : FFragmentParameters::declare(ctx).Color;
  const auto coverage =
      hasCoverage ? ctx.varying<Float1>("Coverage", ShaderVar(this->coverage)) : Value<Float1>();
  ctx.transformedPosition(vertexParams.Matrix, positionCoord);
  ctx.toFragment();
  result.color = color;
  result.coverage = args.ctx.splatCoverage(hasCoverage ? coverage : ctx.constant(1.0f));

  return result;
}

void MeshGeometryProcessor::setData(UniformData* vertexUniformData,
                                    UniformData* fragmentUniformData,
                                    FPCoordTransformIter* transformIter) const {
  FVertexParameters vertexParams = {};
  vertexParams.Matrix = viewMatrix;
  vertexParams.upload(vertexUniformData);

  // For mesh, position is already in local coordinate space (not pre-transformed like shape).
  // Both hasTexCoords and !hasTexCoords cases use identity since coordinates don't need
  // additional transformation - they're already suitable for shader sampling.
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);

  if (!hasColors) {
    FFragmentParameters fragmentParams = {};
    fragmentParams.Color = {commonColor.red, commonColor.green, commonColor.blue,
                            commonColor.alpha};
    fragmentParams.upload(fragmentUniformData);
  }
}

}  // namespace tgfx
