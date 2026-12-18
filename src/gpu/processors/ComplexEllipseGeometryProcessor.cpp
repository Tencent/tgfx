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
  this->setVertexAttributes(
      {&inPosition, &inColor, &inEllipseOffset, &inEllipseRadii, &inEdgeDist, &inStrokeWidth});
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

GeometryProcessor::Result ComplexEllipseGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  auto ellipseOffsets = ctx.varying<Float2>("EllipseOffsets", ShaderVar(inEllipseOffset));
  auto ellipseRadii = ctx.varying<Float4>("EllipseRadii", ShaderVar(inEllipseRadii));
  auto edgeDist = ctx.varying<Float2>("EdgeDist", ShaderVar(inEdgeDist));
  auto strokeWidth =
      stroke ? ctx.varying<Float2>("StrokeWidth", ShaderVar(inStrokeWidth)) : Value<Float2>();
  const auto color = commonColor.has_value() ? FFragmentParameters::declare(ctx).Color
                                             : ctx.varying<Float4>(COLOR, ShaderVar(inColor));

  emitTransforms(args, ctx.coordAttribute(ShaderVar(inPosition)));
  emitPositionIR(args, ShaderVar(inPosition));
  ctx.toFragment();
  result.color = color;
  // The text route declares the stroke-width varying and emits the inner-curve math only for
  // strokes, so each form is its own operator and a fill never reads the width.
  result.coverage = args.ctx.splatCoverage(
      stroke ? ComplexEllipseCoverageStrokeOp::Emit(ctx, ellipseOffsets, ellipseRadii, edgeDist,
                                                    strokeWidth)
             : ComplexEllipseCoverageFillOp::Emit(ctx, ellipseOffsets, ellipseRadii, edgeDist));

  return result;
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
