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

void ShapeInstancedGeometryProcessor::emitCode(EmitArgs& args) const {
  auto& ctx = args.ctx;
  auto varyingHandler = args.varyingHandler;

  // The two matrices register here in the declaration order the hand-written registration used.
  auto p = FVertexParameters::declare(args.irBuilder);

  // UV transforms use the unshifted local coords: the mask texture and shader patterns are
  // local-space, only the device position takes the offset. The transform walk reads the value
  // handed to it, so the local is declared here and passed rather than interned under a name.
  auto local = args.ctx.local<Float2>();
  local.assign((p.UVMatrix * args.ctx.vec3(args.ctx.coordAttribute(ShaderVar(position)),
                                           args.ctx.constant(1.0f)))
                   .xy());
  emitTransforms(args, local.value());

  Varying coverageVar = {};
  if (aa == AAType::Coverage) {
    coverageVar = varyingHandler->addVarying("Coverage", Float1{});
  }

  // Color: per-instance color or opaque white (overridden by shader FP).
  Varying colorVar = {};
  if (hasColors) {
    colorVar = varyingHandler->addVarying("InstanceColor", Float4{});
  }

  // The IR route: both matrix steps (local and the offset-shifted device position) and every
  // optional varying as SSA values. The local value feeds the coordinate transforms the same
  // emitTransforms call above already registered; its name is what the transform walk interns.
  {

    auto ir = args.irBuilder;
    const auto one = ir->CreateConstant(1.0f);
    if (aa == AAType::Coverage) {
      args.ctx.varyingFrom(coverageVar, ShaderVar(coverage));
    }
    if (hasColors) {
      args.ctx.varyingFrom(colorVar, ShaderVar(instanceColor));
    }
    // device position = viewMatrix * position + offset (the shared template).
    const std::string offsetName = offset.name();
    ctx.transformedPosition(p.ViewMatrix, ctx.coordAttribute(ShaderVar(position)),
                            ctx.coordAttribute(ShaderVar(offset)));
    args.ctx.toFragment();
    if (hasColors) {
      args.ctx.out(args.ctx.varyingValue4(colorVar));
    } else {
      const auto one = ctx.constant(1.0f);
      ctx.out(ctx.vec4(one, one, one, one));
    }
    if (aa == AAType::Coverage) {
      const auto coverageIn = coverageVar.value();
      args.ctx.outCoverage(Value<Float1>::Make(args.ctx.ir, coverageIn));
    } else {
      args.ctx.outCoverage(Value<Float1>::Make(args.ctx.ir, one));
    }
  }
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
