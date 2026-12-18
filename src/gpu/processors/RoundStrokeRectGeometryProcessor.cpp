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
  setVertexAttributes(
      {&inPosition, &inCoverage, &inEllipseOffset, &inEllipseRadii, &inUVCoord, &inColor});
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

GeometryProcessor::Result RoundStrokeRectGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  emitTransforms(args, ctx.coordAttribute(ShaderVar(inUVCoord.empty() ? inPosition : inUVCoord)));
  const auto coverage = aaType == AAType::Coverage
                            ? ctx.varying<Float1>("Coverage", ShaderVar(inCoverage))
                            : Value<Float1>();
  const auto radii = aaType == AAType::Coverage
                         ? ctx.varying<Float2>("EllipseRadii", ShaderVar(inEllipseRadii))
                         : Value<Float2>();
  auto offsets = ctx.varying<Float2>("EllipseOffsets", ShaderVar(inEllipseOffset));
  const auto color = commonColor.has_value() ? FFragmentParameters::declare(ctx).Color
                                             : ctx.varying<Float4>(COLOR, ShaderVar(inColor));
  emitPositionIR(args, ShaderVar(inPosition));
  ctx.toFragment();
  result.color = color;
  // The fill path passes the zero radii and the full coverage the operator reads.
  // The text route emits the ramp math only for the coverage form, so each form is its own
  // operator and the non-AA step reads neither the radii nor the per-vertex coverage.
  result.coverage = args.ctx.splatCoverage(
      aaType == AAType::Coverage ? RoundStrokeRectCoverageAAOp::Emit(ctx, offsets, radii, coverage)
                                 : RoundStrokeRectCoverageNonAAOp::Emit(ctx, offsets));

  return result;
}

void RoundStrokeRectGeometryProcessor::setData(UniformData* vertexUniformData,
                                               UniformData* fragmentUniformData,
                                               FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix.value_or(Matrix::I()), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    FFragmentParameters params = {};
    params.Color = {commonColor->red, commonColor->green, commonColor->blue, commonColor->alpha};
    params.upload(fragmentUniformData);
  }
}

}  // namespace tgfx
