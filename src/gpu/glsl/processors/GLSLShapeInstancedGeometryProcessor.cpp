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

#include "GLSLShapeInstancedGeometryProcessor.h"
#include "gpu/VertexShaderBuilder.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char UV_MATRIX[] = "UVMatrix";
constexpr char VIEW_MATRIX[] = "ViewMatrix";
}  // namespace

PlacementPtr<ShapeInstancedGeometryProcessor> ShapeInstancedGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, AAType aa, bool hasColors,
    const Matrix& uvMatrix, const Matrix& stateMatrix) {
  return allocator->make<GLSLShapeInstancedGeometryProcessor>(width, height, aa, hasColors,
                                                              uvMatrix, stateMatrix);
}

GLSLShapeInstancedGeometryProcessor::GLSLShapeInstancedGeometryProcessor(int width, int height,
                                                                         AAType aa, bool hasColors,
                                                                         const Matrix& uvMatrix,
                                                                         const Matrix& stateMatrix)
    : ShapeInstancedGeometryProcessor(width, height, aa, hasColors, uvMatrix, stateMatrix) {
}

void GLSLShapeInstancedGeometryProcessor::emitCode(EmitArgs& args) const {
  auto vertBuilder = args.vertBuilder;
  auto varyingHandler = args.varyingHandler;

  // The two matrices register here in the declaration order the hand-written registration used.
  const auto uvMatrixUniform =
      args.irBuilder->AddOpUniform(UV_MATRIX, SLType::Float3x3, ShaderStage::Vertex);
  const auto viewMatrixUniform =
      args.irBuilder->AddOpUniform(VIEW_MATRIX, SLType::Float3x3, ShaderStage::Vertex);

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
  emitTransforms(args, vertBuilder, varyingHandler, localVar);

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
    ir->SetStage(ShaderStage::Fragment);
    if (hasColors) {
      emitOutputColorIR(args.irBuilder, args.colorOutput, colorVar.value());
    } else {
      const auto color4 = ir->CreateConstruct(SLType::Float4, {one, one, one, one});
      const auto colorOutput = args.colorOutput;
      ir->StoreOutput(colorOutput, color4);
    }
    if (aa == AAType::Coverage) {
      const auto coverageIn = coverageVar.value();
      emitOutputCoverageIR(args.irBuilder, args.coverageOutput, coverageIn, false);
    } else {
      emitOutputCoverageIR(args.irBuilder, args.coverageOutput, one, false);
    }
  }
}

void GLSLShapeInstancedGeometryProcessor::setData(UniformData* vertexUniformData, UniformData*,
                                                  FPCoordTransformIter* transformIter) const {
  vertexUniformData->setData(UV_MATRIX, uvMatrix);
  vertexUniformData->setData(VIEW_MATRIX, viewMatrix);
  // For instanced rendering, emitTransforms uses local coords directly. The coord transform
  // matrices only need the FP's own transform since uvMatrix already recovers local coords.
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
}
}  // namespace tgfx
