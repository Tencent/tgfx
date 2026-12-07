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

#include "ComplexNonAARRectGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

ComplexNonAARRectGeometryProcessor::ComplexNonAARRectGeometryProcessor(
    int width, int height, bool stroke, std::optional<PMColor> commonColor)
    : GeometryProcessor(ClassID()), width(width), height(height), stroke(stroke),
      commonColor(commonColor) {
  inPosition = {"inPosition", VertexFormat::Float2};
  inLocalCoord = {"inLocalCoord", VertexFormat::Float2};
  inXRadii = {"inXRadii", VertexFormat::Float4};
  inYRadii = {"inYRadii", VertexFormat::Float4};
  inRectBounds = {"inRectBounds", VertexFormat::Float4};
  if (!commonColor.has_value()) {
    inColor = {"inColor", VertexFormat::UByte4Normalized};
  }
  if (stroke) {
    inStrokeWidth = {"inStrokeWidth", VertexFormat::Float2};
  }
  this->setVertexAttributes(&inPosition, 7);
}

void ComplexNonAARRectGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = commonColor.has_value() ? 1 : 0;
  flags |= stroke ? 2 : 0;
  bytesKey->write(flags);
}

PlacementPtr<ComplexNonAARRectGeometryProcessor> ComplexNonAARRectGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, bool stroke,
    std::optional<PMColor> commonColor) {
  return allocator->make<ComplexNonAARRectGeometryProcessor>(width, height, stroke, commonColor);
}

void ComplexNonAARRectGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  // Emit attributes

  // Setup color output
  ValueID colorUniformValue = INVALID_VALUE_ID;
  Varying colorVarying = {};
  if (commonColor.has_value()) {
    colorUniformValue = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);
  } else {
    colorVarying = varyingHandler->addVarying(COLOR, SLType::Float4);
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
  emitTransforms(args, varyingHandler, ShaderVar(inPosition.name(), SLType::Float2));

  // The IR route: the same varyings and the coverage call as SSA values, so the SPIR-V path
  // serves this geometry without the text emission.
  {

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
    args.emit.toFragment();
    if (commonColor.has_value()) {
      const auto colorValue = colorUniformValue;
      args.emit.outColor(Value<Float4>::Make(ir, colorValue));
    } else {
      const auto colorValue = colorVarying.value();
      args.emit.outColor(Value<Float4>::Make(ir, colorValue));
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
        ComplexRRectCoverageOp::Emit(
            ir, Value<Float2>::Make(ir, localCoordIn), Value<Float4>::Make(ir, boundsIn),
            Value<Float4>::Make(ir, xRadiiIn), Value<Float4>::Make(ir, yRadiiIn),
            Value<Float2>::Make(ir, strokeWidthIn), stroke ? 1 : 0)
            .id();
    const auto coverage4 = ir->CreateConstruct(
        SLType::Float4, {coverageValue, coverageValue, coverageValue, coverageValue});
    args.emit.outCoverage4(Value<Float4>::Make(ir, coverage4));
  }
}

void ComplexNonAARRectGeometryProcessor::setData(UniformData* vertexUniformData,
                                                 UniformData* fragmentUniformData,
                                                 FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    fragmentUniformData->setData(
        COLOR, std::array<float, 4>{commonColor->red, commonColor->green, commonColor->blue,
                                    commonColor->alpha});
  }
}

}  // namespace tgfx
