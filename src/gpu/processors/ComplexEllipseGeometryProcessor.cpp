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

#include "ComplexEllipseGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

ComplexEllipseGeometryProcessor::ComplexEllipseGeometryProcessor(int width, int height, bool stroke,
                                                                 std::optional<PMColor> commonColor)
    : GeometryProcessor(ClassID()), width(width), height(height), stroke(stroke),
      commonColor(commonColor) {
  inPosition = {"inPosition", VertexFormat::Float2};
  if (!commonColor.has_value()) {
    inColor = {"inColor", VertexFormat::UByte4Normalized};
  }
  inEllipseOffset = {"inEllipseOffset", VertexFormat::Float2};
  inEllipseRadii = {"inEllipseRadii", VertexFormat::Float4};
  inEdgeDist = {"inEdgeDist", VertexFormat::Float2};
  if (stroke) {
    inStrokeWidth = {"inStrokeWidth", VertexFormat::Float2};
  }
  this->setVertexAttributes(&inPosition, 6);
}

void ComplexEllipseGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = stroke ? 1 : 0;
  flags |= commonColor.has_value() ? 2 : 0;
  bytesKey->write(flags);
}

PlacementPtr<ComplexEllipseGeometryProcessor> ComplexEllipseGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, bool stroke,
    std::optional<PMColor> commonColor) {
  return allocator->make<ComplexEllipseGeometryProcessor>(width, height, stroke, commonColor);
}

void ComplexEllipseGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  // Emit attributes

  auto ellipseOffsets = varyingHandler->addVarying("EllipseOffsets", SLType::Float2);

  auto ellipseRadii = varyingHandler->addVarying("EllipseRadii", SLType::Float4);

  auto edgeDist = varyingHandler->addVarying("EdgeDist", SLType::Float2);

  Varying strokeWidthVarying;
  if (stroke) {
    strokeWidthVarying = varyingHandler->addVarying("StrokeWidth", SLType::Float2);
  }

  // Setup pass through color
  ValueID colorUniformValue = INVALID_VALUE_ID;
  Varying colorVarying = {};
  if (commonColor.has_value()) {
    colorUniformValue = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);
  } else {
    colorVarying = varyingHandler->addVarying(COLOR, SLType::Float4);
  }

  // Setup position
  // Emit transforms
  emitTransforms(args, varyingHandler, ShaderVar(inPosition));

  // The IR route: the same varyings and the coverage call as SSA values, so the SPIR-V path
  // serves this geometry without the text emission.
  {

    auto ir = args.irBuilder;
    emitVaryingIR(args, ellipseOffsets, ShaderVar(inEllipseOffset));
    emitVaryingIR(args, ellipseRadii, ShaderVar(inEllipseRadii));
    emitVaryingIR(args, edgeDist, ShaderVar(inEdgeDist));
    if (stroke) {
      emitVaryingIR(args, strokeWidthVarying, ShaderVar(inStrokeWidth));
    }
    if (!commonColor.has_value()) {
      emitVaryingIR(args, colorVarying, ShaderVar(inColor));
    }
    emitPositionIR(args, ShaderVar(inPosition));
    args.emit.toFragment();
    if (commonColor.has_value()) {
      const auto colorValue = colorUniformValue;
      args.emit.outColor(Value<Float4>::Make(ir, colorValue));
    } else {
      const auto colorValue = colorVarying.value();
      args.emit.outColor(Value<Float4>::Make(ir, colorValue));
    }
    const auto offsetsIn = ellipseOffsets.value();
    const auto radiiIn = ellipseRadii.value();
    const auto edgeDistIn = edgeDist.value();
    ValueID strokeWidthIn = INVALID_VALUE_ID;
    if (stroke) {
      strokeWidthIn = strokeWidthVarying.value();
    } else {
      const auto zero = ir->CreateConstant(0.0f);
      strokeWidthIn = ir->CreateConstruct(SLType::Float2, {zero, zero});
    }
    const auto coverageValue =
        ComplexEllipseCoverageOp::Emit(ir, Value<Float2>::Make(ir, offsetsIn),
                                       Value<Float4>::Make(ir, radiiIn),
                                       Value<Float2>::Make(ir, edgeDistIn),
                                       Value<Float2>::Make(ir, strokeWidthIn), stroke ? 1 : 0)
            .id();
    const auto coverage4 = ir->CreateConstruct(
        SLType::Float4, {coverageValue, coverageValue, coverageValue, coverageValue});
    args.emit.outCoverage4(Value<Float4>::Make(ir, coverage4));
  }
}

void ComplexEllipseGeometryProcessor::setData(UniformData* vertexUniformData,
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
