/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "RoundStrokeRectGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

RoundStrokeRectGeometryProcessor::RoundStrokeRectGeometryProcessor(
    AAType aaType, std::optional<PMColor> commonColor, std::optional<Matrix> uvMatrix)
    : GeometryProcessor(ClassID()), aaType(aaType), commonColor(commonColor), uvMatrix(uvMatrix) {
  inPosition = {"inPosition", VertexFormat::Float2};
  if (aaType == AAType::Coverage) {
    inCoverage = {"inCoverage", VertexFormat::Float};
  }
  inEllipseOffset = {"inEllipseOffset", VertexFormat::Float2};
  if (aaType == AAType::Coverage) {
    inEllipseRadii = {"inEllipseRadii", VertexFormat::Float2};
  }
  if (!uvMatrix.has_value()) {
    inUVCoord = {"inUVCoord", VertexFormat::Float2};
  }
  if (!commonColor.has_value()) {
    inColor = {"inColor", VertexFormat::UByte4Normalized};
  }
  setVertexAttributes(&inPosition, 6);
}

void RoundStrokeRectGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = aaType == AAType::Coverage ? 1 : 0;
  flags |= commonColor.has_value() ? 2 : 0;
  flags |= uvMatrix.has_value() ? 4 : 0;
  bytesKey->write(flags);
}

PlacementPtr<RoundStrokeRectGeometryProcessor> RoundStrokeRectGeometryProcessor::Make(
    BlockAllocator* allocator, AAType aaType, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix) {
  return allocator->make<RoundStrokeRectGeometryProcessor>(aaType, commonColor, uvMatrix);
}

void RoundStrokeRectGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  auto& uvCoordsVar = inUVCoord.empty() ? inPosition : inUVCoord;
  emitTransforms(args, varyingHandler, ShaderVar(uvCoordsVar));

  Varying ellipseRadii;
  Varying coverageVar;
  if (aaType == AAType::Coverage) {
    coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
    ellipseRadii = varyingHandler->addVarying("EllipseRadii", SLType::Float2);
  }

  auto ellipseOffsets = varyingHandler->addVarying("EllipseOffsets", SLType::Float2);

  ValueID colorUniformValue = INVALID_VALUE_ID;
  Varying colorVar = {};
  if (commonColor.has_value()) {
    colorUniformValue = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);
  } else {
    colorVar = varyingHandler->addVarying(COLOR, SLType::Float4);
  }

  // The IR route: the same varyings and the coverage call as SSA values, so the SPIR-V path
  // serves this geometry without the text emission.
  {

    auto ir = args.irBuilder;
    if (aaType == AAType::Coverage) {
      emitVaryingIR(args, coverageVar, ShaderVar(inCoverage));
      emitVaryingIR(args, ellipseRadii, ShaderVar(inEllipseRadii));
    }
    emitVaryingIR(args, ellipseOffsets, ShaderVar(inEllipseOffset));
    if (!commonColor.has_value()) {
      emitVaryingIR(args, colorVar, ShaderVar(inColor));
    }
    emitPositionIR(args, ShaderVar(inPosition));
    args.emit.toFragment();
    if (commonColor.has_value()) {
      const auto colorValue = colorUniformValue;
      args.emit.outColor(Value<Float4>::Make(ir, colorValue));
    } else {
      const auto colorValue = colorVar.value();
      args.emit.outColor(Value<Float4>::Make(ir, colorValue));
    }
    const auto offsetsValue = ellipseOffsets.value();
    ValueID radiiValue = INVALID_VALUE_ID;
    ValueID coverageValue = INVALID_VALUE_ID;
    int32_t aaFlag = 0;
    if (aaType == AAType::Coverage) {
      radiiValue = ellipseRadii.value();
      coverageValue = coverageVar.value();
      aaFlag = 1;
    } else {
      const auto zero = ir->CreateConstant(0.0f);
      radiiValue = ir->CreateConstruct(SLType::Float2, {zero, zero});
      coverageValue = ir->CreateConstant(1.0f);
    }
    const auto coverageResult =
        RoundStrokeRectCoverageOp::Emit(ir, Value<Float2>::Make(ir, offsetsValue),
                                        Value<Float2>::Make(ir, radiiValue),
                                        Value<Float1>::Make(ir, coverageValue), aaFlag)
            .id();
    const auto coverage4 = ir->CreateConstruct(
        SLType::Float4, {coverageResult, coverageResult, coverageResult, coverageResult});
    args.emit.outCoverage4(Value<Float4>::Make(ir, coverage4));
  }
}

void RoundStrokeRectGeometryProcessor::setData(UniformData* vertexUniformData,
                                               UniformData* fragmentUniformData,
                                               FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix.value_or(Matrix::I()), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    fragmentUniformData->setData(
        COLOR, std::array<float, 4>{commonColor->red, commonColor->green, commonColor->blue,
                                    commonColor->alpha});
  }
}

}  // namespace tgfx
