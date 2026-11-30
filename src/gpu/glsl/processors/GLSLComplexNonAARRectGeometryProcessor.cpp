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

#include "GLSLComplexNonAARRectGeometryProcessor.h"
#include "GeneratedProcessorUniforms.h"
#include "GeneratedOperators.h"

namespace tgfx {
PlacementPtr<ComplexNonAARRectGeometryProcessor> ComplexNonAARRectGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, bool stroke,
    std::optional<PMColor> commonColor) {
  return allocator->make<GLSLComplexNonAARRectGeometryProcessor>(width, height, stroke,
                                                                 commonColor);
}

GLSLComplexNonAARRectGeometryProcessor::GLSLComplexNonAARRectGeometryProcessor(
    int width, int height, bool stroke, std::optional<PMColor> commonColor)
    : ComplexNonAARRectGeometryProcessor(width, height, stroke, commonColor) {
}

void GLSLComplexNonAARRectGeometryProcessor::emitCode(EmitArgs& args) const {
  auto vertBuilder = args.vertBuilder;
  auto varyingHandler = args.varyingHandler;
  auto uniformHandler = args.uniformHandler;

  // Emit attributes

  // Setup color output
  ValueID colorUniformValue = INVALID_VALUE_ID;
  Varying colorVarying = {};
  if (commonColor.has_value()) {
    colorUniformValue =
        args.irBuilder != nullptr ? ComplexNonAARRectDeclare::Color(args.irBuilder)
                                                : INVALID_VALUE_ID;
  } else {
    colorVarying = varyingHandler->addVarying("Color", SLType::Float4);
  }

  // Output position using RTAdjust uniform

  // Pass local coordinates to fragment shader
  auto localCoordVarying = varyingHandler->addVarying("localCoord", SLType::Float2);

  // Pass per-corner radii to fragment shader
  auto xRadiiVarying = varyingHandler->addVarying("xRadii", SLType::Float4);
  auto yRadiiVarying = varyingHandler->addVarying("yRadii", SLType::Float4);

  // Pass rect bounds to fragment shader
  auto boundsVarying = varyingHandler->addVarying("rectBounds", SLType::Float4);

  // Pass stroke width to fragment shader (stroke mode only)
  Varying strokeWidthVarying;
  if (stroke) {
    strokeWidthVarying = varyingHandler->addVarying("strokeWidth", SLType::Float2);
  }

  // Emit transforms using position as UV coordinates.
  emitTransforms(args, vertBuilder, varyingHandler, uniformHandler,
                 ShaderVar(inPosition.name(), SLType::Float2));

  // The IR route: the same varyings and the coverage call as SSA values, so the SPIR-V path
  // serves this geometry without the text emission.
  if (args.irBuilder != nullptr) {
    auto ir = args.irBuilder;
    if (!commonColor.has_value()) {
      emitVaryingIR(args, colorVarying, ShaderVar(inColor));
    }
    emitPositionIR(args, ShaderVar(inPosition));
    emitVaryingIR(args, localCoordVarying, ShaderVar(inLocalCoord));
    emitVaryingIR(args, xRadiiVarying, ShaderVar(inXRadii));
    emitVaryingIR(args, yRadiiVarying, ShaderVar(inYRadii));
    emitVaryingIR(args, boundsVarying, ShaderVar(inRectBounds));
    if (stroke) {
      emitVaryingIR(args, strokeWidthVarying, ShaderVar(inStrokeWidth));
    }
    ir->SetStage(ShaderStage::Fragment);
    if (commonColor.has_value()) {
      const auto colorValue = colorUniformValue;
      const auto colorOutput = args.outputColorValue = ir->InternValue(args.outputColor, SLType::Float4, Precision::High,
                                               IRValueKind::Local);
      ir->StoreOutput(colorOutput, colorValue);
    } else {
      const auto colorValue = colorVarying.value();
      const auto colorOutput = args.outputColorValue = ir->InternValue(args.outputColor, SLType::Float4, Precision::High,
                                               IRValueKind::Local);
      ir->StoreOutput(colorOutput, colorValue);
    }
    const auto localCoordIn = localCoordVarying.value();
    const auto boundsIn = boundsVarying.value();
    const auto xRadiiIn = xRadiiVarying.value();
    const auto yRadiiIn = yRadiiVarying.value();
    ValueID strokeWidthIn = INVALID_VALUE_ID;
    if (stroke) {
      strokeWidthIn = strokeWidthVarying.value();
    } else {
      const auto zero = ir->CreateConstant(0.0f);
      strokeWidthIn = ir->CreateConstruct(SLType::Float2, {zero, zero});
    }
    const auto coverageValue =
        ComplexRRectCoverageOp::Emit(ir,  localCoordIn, boundsIn, xRadiiIn,
                                      yRadiiIn, strokeWidthIn, stroke ? 1 : 0);
    const auto coverage4 = ir->CreateConstruct(
        SLType::Float4, {coverageValue, coverageValue, coverageValue, coverageValue});
    const auto coverageOutput = args.outputCoverageValue = ir->InternValue(args.outputCoverage, SLType::Float4,
                                                Precision::High, IRValueKind::Local);
    ir->StoreOutput(coverageOutput, coverage4);
  }

  // Fragment shader - evaluate the per-corner round rect through the shared SDF. The stroke form
  // rides the function's runtime flag as a literal, so the driver folds the arm this draw does
  // not use.
  if (stroke) {
  } else {
  }
}

void GLSLComplexNonAARRectGeometryProcessor::setData(UniformData* vertexUniformData,
                                                     UniformData* fragmentUniformData,
                                                     FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    ComplexNonAARRectFragmentUniforms uniforms = {};
      uniforms.Color = {commonColor->red, commonColor->green, commonColor->blue,
                        commonColor->alpha};
      uniforms.upload(fragmentUniformData);
  }
}
}  // namespace tgfx
