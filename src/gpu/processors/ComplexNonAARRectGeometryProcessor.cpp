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
  this->setVertexAttributes(
      {&inPosition, &inLocalCoord, &inXRadii, &inYRadii, &inRectBounds, &inColor, &inStrokeWidth});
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

GeometryProcessor::Result ComplexNonAARRectGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  const auto color = commonColor.has_value() ? FFragmentParameters::declare(ctx).Color
                                             : ctx.varying<Float4>(COLOR, ShaderVar(inColor));
  auto localCoord = ctx.varying<Float2>("localCoord", ShaderVar(inLocalCoord));
  auto bounds = ctx.varying<Float4>("rectBounds", ShaderVar(inRectBounds));
  auto xRadii = ctx.varying<Float4>("xRadii", ShaderVar(inXRadii));
  auto yRadii = ctx.varying<Float4>("yRadii", ShaderVar(inYRadii));
  auto strokeWidth =
      stroke ? ctx.varying<Float2>("strokeWidth", ShaderVar(inStrokeWidth)) : Value<Float2>();

  emitTransforms(args, ctx.coordAttribute(ShaderVar(inPosition)));
  emitPositionIR(args, ShaderVar(inPosition));
  ctx.toFragment();
  result.color = color;
  // The text route emits the inner arc and inner rect tests only for strokes, so each form is its
  // own operator and a fill never reads the width.
  result.coverage = args.ctx.splatCoverage(
      stroke
          ? ComplexRRectCoverageStrokeOp::Emit(ctx, localCoord, bounds, xRadii, yRadii, strokeWidth)
          : ComplexRRectCoverageFillOp::Emit(ctx, localCoord, bounds, xRadii, yRadii));

  return result;
}

void ComplexNonAARRectGeometryProcessor::setData(UniformData* vertexUniformData,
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
