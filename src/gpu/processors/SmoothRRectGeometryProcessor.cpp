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

#include "SmoothRRectGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {
SmoothRRectGeometryProcessor::SmoothRRectGeometryProcessor(int width, int height, bool antiAlias,
                                                           std::optional<PMColor> commonColor,
                                                           bool stroke, bool unscaledGeometry)
    : GeometryProcessor(ClassID()), width(width), height(height), antiAlias(antiAlias),
      stroke(stroke), unscaledGeometry(unscaledGeometry), commonColor(commonColor) {
  inPosition = {"inPosition", VertexFormat::Float2};
  inLocalCoord = {"inLocalCoord", VertexFormat::Float2};
  inXRadii = {"inXRadii", VertexFormat::Float4};
  inYRadii = {"inYRadii", VertexFormat::Float4};
  inSmoothness = {"inSmoothness", VertexFormat::Float};
  inRectBounds = {"inRectBounds", VertexFormat::Float4};
  if (!commonColor.has_value()) {
    inColor = {"inColor", VertexFormat::UByte4Normalized};
  }
  if (stroke) {
    inHalfStrokeWidth = {"inHalfStrokeWidth", VertexFormat::Float};
  }
  if (unscaledGeometry && antiAlias) {
    inInvScale = {"inInvScale", VertexFormat::Float2};
  }
  this->setVertexAttributes({&inPosition, &inLocalCoord, &inXRadii, &inYRadii, &inSmoothness,
                             &inRectBounds, &inColor, &inHalfStrokeWidth, &inInvScale});
}

void SmoothRRectGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t key = commonColor.has_value() ? 1u : 0u;
  key |= stroke ? 2u : 0u;
  // unscaledGeometry changes the generated code only when antiAlias is true.
  key |= (unscaledGeometry && antiAlias) ? 4u : 0u;
  // antiAlias also changes the generated code of fills and baked strokes, where unscaledGeometry is
  // false, so it needs its own bit.
  key |= antiAlias ? 8u : 0u;
  bytesKey->write(key);
}

PlacementPtr<SmoothRRectGeometryProcessor> SmoothRRectGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, bool antiAlias,
    std::optional<PMColor> commonColor, bool stroke, bool unscaledGeometry) {
  return allocator->make<SmoothRRectGeometryProcessor>(width, height, antiAlias, commonColor,
                                                       stroke, unscaledGeometry);
}

GeometryProcessor::Result SmoothRRectGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  const auto color = commonColor.has_value() ? FFragmentParameters::declare(ctx).Color
                                             : ctx.varying<Float4>(COLOR, ShaderVar(inColor));
  auto localCoord = ctx.varying<Float2>("localCoord", ShaderVar(inLocalCoord));
  // The per-shape values are constant across a shape's vertices, so they travel flat.
  auto xRadii = ctx.varying<Float4>("xRadii", ShaderVar(inXRadii), true);
  auto yRadii = ctx.varying<Float4>("yRadii", ShaderVar(inYRadii), true);
  auto bounds = ctx.varying<Float4>("rectBounds", ShaderVar(inRectBounds), true);
  auto halfStrokeWidth =
      stroke ? ctx.varying<Float1>("halfStrokeWidth", ShaderVar(inHalfStrokeWidth), true)
             : Value<Float1>();
  const bool aaUnscaledGeometry = unscaledGeometry && antiAlias;
  auto invScale = aaUnscaledGeometry ? ctx.varying<Float2>("invScale", ShaderVar(inInvScale), true)
                                     : Value<Float2>();

  // The contour coefficients depend only on the shape's smoothness, so the vertex stage computes
  // them once instead of every fragment repeating the trigonometry.
  auto smoothness = ctx.attribute<Float1>(ShaderVar(inSmoothness));
  auto curveCoeffs = ctx.varying<Float4>("curveCoeffs", true);
  ctx.storeVarying(curveCoeffs, SmoothCornerCurveCoeffsOp::Emit(ctx, smoothness));
  auto arcCoeffs = ctx.varying<Float3>("arcCoeffs", true);
  ctx.storeVarying(arcCoeffs, SmoothCornerArcCoeffsOp::Emit(ctx, smoothness));

  emitTransforms(args, ctx.coordAttribute(ShaderVar(inPosition)));
  emitPositionIR(args, ShaderVar(inPosition));
  ctx.toFragment();

  result.color = color;
  // The corner forms differ in the distance they read and in the iteration count of the cubic
  // solver, so each combination of stroke, antialiasing and geometry frame is its own operator.
  if (aaUnscaledGeometry) {
    result.coverage = ctx.splatCoverage(
        SmoothRRectDrawStrokeUnscaledAAOp::Emit(ctx, localCoord, bounds, xRadii, yRadii,
                                                curveCoeffs, arcCoeffs, halfStrokeWidth, invScale));
  } else if (stroke) {
    result.coverage = ctx.splatCoverage(
        antiAlias ? SmoothRRectDrawStrokeAAOp::Emit(ctx, localCoord, bounds, xRadii, yRadii,
                                                    curveCoeffs, arcCoeffs, halfStrokeWidth)
                  : SmoothRRectDrawStrokeNonAAOp::Emit(ctx, localCoord, bounds, xRadii, yRadii,
                                                       curveCoeffs, arcCoeffs, halfStrokeWidth));
  } else {
    result.coverage = ctx.splatCoverage(
        antiAlias ? SmoothRRectDrawFillAAOp::Emit(ctx, localCoord, bounds, xRadii, yRadii,
                                                  curveCoeffs, arcCoeffs)
                  : SmoothRRectDrawFillNonAAOp::Emit(ctx, localCoord, bounds, xRadii, yRadii,
                                                     curveCoeffs, arcCoeffs));
  }
  return result;
}

void SmoothRRectGeometryProcessor::setData(UniformData* vertexUniformData,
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
