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

#include "GLSLRoundStrokeRectGeometryProcessor.h"
#include "GeneratedProcessorUniforms.h"
#include "GeneratedOperators.h"

namespace tgfx {
PlacementPtr<RoundStrokeRectGeometryProcessor> RoundStrokeRectGeometryProcessor::Make(
    BlockAllocator* allocator, AAType aaType, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix) {
  return allocator->make<GLSLRoundStrokeRectGeometryProcessor>(aaType, commonColor, uvMatrix);
}

GLSLRoundStrokeRectGeometryProcessor::GLSLRoundStrokeRectGeometryProcessor(
    AAType aaType, std::optional<PMColor> commonColor, std::optional<Matrix> uvMatrix)
    : RoundStrokeRectGeometryProcessor(aaType, commonColor, uvMatrix) {
}

void GLSLRoundStrokeRectGeometryProcessor::emitCode(EmitArgs& args) const {
  auto vertBuilder = args.vertBuilder;
  auto varyingHandler = args.varyingHandler;
  auto uniformHandler = args.uniformHandler;

  auto& uvCoordsVar = inUVCoord.empty() ? inPosition : inUVCoord;
  emitTransforms(args, vertBuilder, varyingHandler, uniformHandler, ShaderVar(uvCoordsVar));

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
    colorUniformValue =
        args.irBuilder != nullptr ? RoundStrokeRectDeclare::Color(args.irBuilder)
                                                : INVALID_VALUE_ID;
  } else {
    colorVar = varyingHandler->addVarying("Color", SLType::Float4);
  }

  // The IR route: the same varyings and the coverage call as SSA values, so the SPIR-V path
  // serves this geometry without the text emission.
  if (args.irBuilder != nullptr) {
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
    ir->SetStage(ShaderStage::Fragment);
    if (commonColor.has_value()) {
      const auto colorValue = colorUniformValue;
      const auto colorOutput = args.outputColorValue = ir->InternValue(args.outputColor, SLType::Float4, Precision::High,
                                               IRValueKind::Local);
      ir->StoreOutput(colorOutput, colorValue);
    } else {
      const auto colorValue = colorVar.value();
      const auto colorOutput = args.outputColorValue = ir->InternValue(args.outputColor, SLType::Float4, Precision::High,
                                               IRValueKind::Local);
      ir->StoreOutput(colorOutput, colorValue);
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
    const auto coverageResult = RoundStrokeRectCoverageOp::Emit(ir, 
                                                                offsetsValue, radiiValue,
                                                                coverageValue, aaFlag);
    const auto coverage4 = ir->CreateConstruct(
        SLType::Float4, {coverageResult, coverageResult, coverageResult, coverageResult});
    const auto coverageOutput = args.outputCoverageValue = ir->InternValue(args.outputCoverage, SLType::Float4,
                                                Precision::High, IRValueKind::Local);
    ir->StoreOutput(coverageOutput, coverage4);
  }
}

void GLSLRoundStrokeRectGeometryProcessor::setData(UniformData* vertexUniformData,
                                                   UniformData* fragmentUniformData,
                                                   FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix.value_or(Matrix::I()), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    RoundStrokeRectFragmentUniforms uniforms = {};
      uniforms.Color = {commonColor->red, commonColor->green, commonColor->blue,
                        commonColor->alpha};
      uniforms.upload(fragmentUniformData);
  }
}

}  // namespace tgfx
