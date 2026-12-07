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
  Value<Float4> colorUniformValue = {};
  Varying colorVarying = {};
  if (commonColor.has_value()) {
    colorUniformValue = FFragmentParameters::declare(args.irBuilder).Color;
  } else {
    colorVarying = varyingHandler->addVarying(COLOR, SLType::Float4);
  }

  // Setup position
  // Emit transforms
  emitTransforms(args, args.ctx.coordAttribute(ShaderVar(inPosition)));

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
      args.emit.outColor(colorUniformValue);
    } else {
      args.emit.outColor(args.ctx.varyingValue4(colorVarying));
    }
    const auto offsetsIn = args.ctx.varyingValue2(ellipseOffsets);
    const auto radiiIn = args.ctx.varyingValue4(ellipseRadii);
    const auto edgeDistIn = args.ctx.varyingValue2(edgeDist);
    Value<Float2> strokeWidthIn = {};
    if (stroke) {
      strokeWidthIn = args.ctx.varyingValue2(strokeWidthVarying);
    } else {
      const auto zero = Float(ir, 0.0f);
      strokeWidthIn = Splat<Float2>(ir, zero);
    }
    args.emit.outCoverage(ComplexEllipseCoverageOp::Emit(ir, offsetsIn, radiiIn, edgeDistIn,
                                                        strokeWidthIn, stroke ? 1 : 0));
  }
}

void ComplexEllipseGeometryProcessor::setData(UniformData* vertexUniformData,
                                              UniformData* fragmentUniformData,
                                              FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    FFragmentParameters params = {};
    params.Color = {commonColor->red, commonColor->green, commonColor->blue, commonColor->alpha};
    params.upload(fragmentUniformData);
  }
}

}  // namespace tgfx
