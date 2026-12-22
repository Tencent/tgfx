/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "EllipseGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {

EllipseGeometryProcessor::EllipseGeometryProcessor(int width, int height, bool stroke,
                                                   std::optional<PMColor> commonColor)
    : GeometryProcessor(ClassID()), width(width), height(height), stroke(stroke),
      commonColor(commonColor) {
  inPosition = {"inPosition", VertexFormat::Float2};
  if (!commonColor.has_value()) {
    inColor = {"inColor", VertexFormat::UByte4Normalized};
  }
  inEllipseOffset = {"inEllipseOffset", VertexFormat::Float2};
  inEllipseRadii = {"inEllipseRadii", VertexFormat::Float4};
  this->setVertexAttributes({&inPosition, &inColor, &inEllipseOffset, &inEllipseRadii});
}

void EllipseGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = stroke ? 1 : 0;
  flags |= commonColor.has_value() ? 2 : 0;
  bytesKey->write(flags);
}

PlacementPtr<EllipseGeometryProcessor> EllipseGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, bool stroke,
    std::optional<PMColor> commonColor) {
  return allocator->make<EllipseGeometryProcessor>(width, height, stroke, commonColor);
}

GeometryProcessor::Result EllipseGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  auto ellipseOffsets = ctx.varying<Float2>("EllipseOffsets", ShaderVar(inEllipseOffset));
  auto ellipseRadii = ctx.varying<Float4>("EllipseRadii", ShaderVar(inEllipseRadii));
  const auto color = commonColor.has_value() ? FFragmentParameters::declare(ctx).Color
                                             : ctx.varying<Float4>(COLOR, ShaderVar(inColor));

  emitTransforms(args, ctx.coordAttribute(ShaderVar(inPosition)));
  emitPositionIR(args, ShaderVar(inPosition));
  ctx.toFragment();
  result.color = color;
  // The text route emits the inner-curve math only for strokes, so each form is its own operator.
  result.coverage =
      args.ctx.splatCoverage(stroke ? ops::EllipseCoverageStroke(ctx, ellipseOffsets, ellipseRadii)
                                    : ops::EllipseCoverageFill(ctx, ellipseOffsets, ellipseRadii));

  return result;
}

void EllipseGeometryProcessor::setData(UniformData* vertexUniformData,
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
