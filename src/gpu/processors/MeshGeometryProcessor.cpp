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
#include "gpu/emit/UniformStruct.h"

namespace tgfx {

namespace {

TGFX_VERTEX_UNIFORM_STRUCT(FVertexParameters, (Float3x3, Matrix))

}  // namespace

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

void MeshGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  auto vertexParams = FVertexParameters::declare(args.irBuilder);
  const ValueID matrixUniform = vertexParams.Matrix.id();

  const std::string positionName = "position";

  // Handle texture coordinates for FragmentProcessor
  Varying texCoordVar = {};
  if (hasTexCoords) {
    // User provided texCoords, pass them through
    texCoordVar = varyingHandler->addVarying("TexCoord", SLType::Float2);
    emitTransforms(args, varyingHandler, ShaderVar(texCoord));
  } else {
    // No user texCoords, use position with uvMatrix (like DefaultGeometryProcessor)
    emitTransforms(args, varyingHandler, ShaderVar(position));
  }

  ValueID colorUniformValue = INVALID_VALUE_ID;
  Varying colorVar = {};
  if (hasColors) {
    colorVar = varyingHandler->addVarying(COLOR, SLType::Float4);
  } else {
    colorUniformValue = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);
  }

  // Handle coverage for anti-aliasing
  Varying coverageVar = {};
  if (hasCoverage) {
    coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
  }

  // The IR route: the transformed position and every optional varying as SSA values.
  {

    auto ir = args.irBuilder;
    if (hasTexCoords) {
      emitVaryingIR(args, texCoordVar, ShaderVar(texCoord));
    }
    if (hasColors) {
      emitVaryingIR(args, colorVar, ShaderVar(color));
    }
    if (hasCoverage) {
      emitVaryingIR(args, coverageVar, ShaderVar(coverage));
    }
    emitPositionTransformIR(ir, position.name(), SLType::Float2, matrixUniform);
    const auto one = ir->CreateConstant(1.0f);
    args.emit.toFragment();
    if (hasColors) {
      args.emit.outColor(Value<Float4>::Make(args.emit.ir, colorVar.value()));
    } else {
      args.emit.outColor(Value<Float4>::Make(args.emit.ir, colorUniformValue));
    }
    if (hasCoverage) {
      const auto coverageIn = coverageVar.value();
      args.emit.outCoverage(Value<Float1>::Make(args.emit.ir, coverageIn));
    } else {
      args.emit.outCoverage(Value<Float1>::Make(args.emit.ir, one));
    }
  }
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
    fragmentUniformData->setData(COLOR, std::array<float, 4>{commonColor.red, commonColor.green,
                                                             commonColor.blue, commonColor.alpha});
  }
}

}  // namespace tgfx
