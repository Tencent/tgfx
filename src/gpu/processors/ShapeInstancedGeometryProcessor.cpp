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
#include "gpu/emit/UniformStruct.h"

namespace tgfx {

namespace {

TGFX_VERTEX_UNIFORM_STRUCT(FVertexParameters, (Float3x3, UVMatrix), (Float3x3, ViewMatrix))

}  // namespace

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
  auto varyingHandler = args.varyingHandler;

  // The two matrices register here in the declaration order the hand-written registration used.
  auto p = FVertexParameters::declare(args.irBuilder);
  const auto uvMatrixUniform = p.UVMatrix.id();
  const auto viewMatrixUniform = p.ViewMatrix.id();

  // UV transforms use the unshifted local coords ('local'): the mask texture and shader patterns
  // are local-space, only the device position takes the offset. The IR route computes the value
  // before the transform walk, so the walk's varying store reads an already-defined value.
  {

    auto ir = args.irBuilder;
    const auto one = ir->CreateConstant(1.0f);
    const auto positionValue = ir->FindValue(position.name());
    if (positionValue == INVALID_VALUE_ID) {
      ir->MarkFailed("the instanced position has no attribute value");
      return;
    }
    const auto position3 = ir->CreateConstruct(SLType::Float3, {positionValue, one});
    const auto uvMatrixValue = uvMatrixUniform;
    const auto localTrans = Mul(ir, uvMatrixValue, position3);
    const auto localXY = ir->CreateSwizzle(localTrans, "xy");
    // The transform walk interns 'local' by name; minting a fresh value would split the name into
    // two ids the printer must rename apart, and the transform would read the empty one. The
    // coordinate binder's value handoff retires this name coupling with the binder rewrite.
    const auto local =
        ir->InternValue("local", SLType::Float2, Precision::High, IRValueKind::Local);
    ir->Assign({local, ""}, localXY);
  }
  ShaderVar localVar("local", SLType::Float2);
  emitTransforms(args, varyingHandler, localVar);

  Varying coverageVar = {};
  if (aa == AAType::Coverage) {
    coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
  }

  // Color: per-instance color or opaque white (overridden by shader FP).
  Varying colorVar = {};
  if (hasColors) {
    colorVar = varyingHandler->addVarying("InstanceColor", SLType::Float4);
  }

  // The IR route: both matrix steps (local and the offset-shifted device position) and every
  // optional varying as SSA values. The local value feeds the coordinate transforms the same
  // emitTransforms call above already registered; its name is what the transform walk interns.
  {

    auto ir = args.irBuilder;
    const auto one = ir->CreateConstant(1.0f);
    if (aa == AAType::Coverage) {
      emitVaryingIR(args, coverageVar, ShaderVar(coverage));
    }
    if (hasColors) {
      emitVaryingIR(args, colorVar, ShaderVar(instanceColor));
    }
    // device position = viewMatrix * position + offset (the shared template).
    const std::string offsetName = offset.name();
    emitPositionTransformIR(args.irBuilder, position.name(), SLType::Float2, viewMatrixUniform,
                            &offsetName);
    args.emit.toFragment();
    if (hasColors) {
      args.emit.outColor(Value<Float4>::Make(args.emit.ir, colorVar.value()));
    } else {
      const auto color4 = ir->CreateConstruct(SLType::Float4, {one, one, one, one});
      args.emit.outColor(Value<Float4>::Make(ir, color4));
    }
    if (aa == AAType::Coverage) {
      const auto coverageIn = coverageVar.value();
      args.emit.outCoverage(Value<Float1>::Make(args.emit.ir, coverageIn));
    } else {
      args.emit.outCoverage(Value<Float1>::Make(args.emit.ir, one));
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
