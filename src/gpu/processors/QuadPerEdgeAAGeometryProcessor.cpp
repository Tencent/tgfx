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

#include "QuadPerEdgeAAGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/CoordTransform.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {

QuadPerEdgeAAGeometryProcessor::QuadPerEdgeAAGeometryProcessor(AAType aa,
                                                               std::optional<PMColor> commonColor,
                                                               std::optional<Matrix> uvMatrix,
                                                               bool hasSubset)
    : GeometryProcessor(ClassID()), aa(aa), commonColor(commonColor), uvMatrix(uvMatrix),
      hasSubset(hasSubset) {
  position = {"aPosition", VertexFormat::Float2};
  if (aa == AAType::Coverage) {
    coverage = {"inCoverage", VertexFormat::Float};
  }
  if (!uvMatrix.has_value()) {
    uvCoord = {"uvCoord", VertexFormat::Float2};
  }
  if (!commonColor.has_value()) {
    color = {"inColor", VertexFormat::UByte4Normalized};
  }
  if (hasSubset) {
    subset = {"texSubset", VertexFormat::Float4};
  }
  setVertexAttributes({&position, &coverage, &uvCoord, &color, &subset});
}

void QuadPerEdgeAAGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = aa == AAType::Coverage ? 1 : 0;
  flags |= commonColor.has_value() ? 2 : 0;
  flags |= uvMatrix.has_value() ? 4 : 0;
  flags |= hasSubset ? 8 : 0;
  bytesKey->write(flags);
}

namespace {
std::string SubsetMatrixName(size_t index) {
  return "texSubsetMatrix_" + std::to_string(index);
}
std::string SubsetTransformName(size_t index) {
  return "texSubsetTransform_" + std::to_string(index);
}
}  // namespace

PlacementPtr<QuadPerEdgeAAGeometryProcessor> QuadPerEdgeAAGeometryProcessor::Make(
    BlockAllocator* allocator, AAType aa, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix, bool hasSubset) {
  return allocator->make<QuadPerEdgeAAGeometryProcessor>(aa, commonColor, uvMatrix, hasSubset);
}

GeometryProcessor::Result QuadPerEdgeAAGeometryProcessor::emitCode(EmitArgs& args) const {
  GeometryProcessor::Result result = {};
  auto& ctx = args.ctx;

  emitTransforms(args, ctx.coordAttribute(ShaderVar(uvCoord.empty() ? position : uvCoord)));
  const auto coverage = aa == AAType::Coverage
                            ? ctx.varying<Float1>("Coverage", ShaderVar(this->coverage))
                            : Value<Float1>();
  const auto color = commonColor.has_value() ? FFragmentParameters::declare(ctx).Color
                                             : ctx.varying<Float4>(COLOR, ShaderVar(this->color));
  emitPositionIR(args, ShaderVar(position));
  ctx.toFragment();
  result.coverage = args.ctx.splatCoverage(aa == AAType::Coverage ? coverage : ctx.constant(1.0f));
  result.color = color;

  return result;
}

void QuadPerEdgeAAGeometryProcessor::setData(UniformData* vertexUniformData,
                                             UniformData* fragmentUniformData,
                                             FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix.value_or(Matrix::I()), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    FFragmentParameters params = {};
    params.Color = {commonColor->red, commonColor->green, commonColor->blue, commonColor->alpha};
    params.upload(fragmentUniformData);
  }
}

void QuadPerEdgeAAGeometryProcessor::onSetSubsetData(UniformData* uniformData,
                                                     const CoordTransform* coordTransform,
                                                     size_t index) const {
  uniformData->setData(SubsetMatrixName(index), coordTransform->matrix);
  const auto matrix = coordTransform->getPixelToTextureMatrix();
  DEBUG_ASSERT(matrix.isScaleTranslate());
  const float transform[] = {matrix.getScaleX(), matrix.getScaleY(), matrix.getTranslateX(),
                             matrix.getTranslateY()};
  uniformData->setData(SubsetTransformName(index), transform);
}

static Value<Float2> TransformSubsetCorner(const ShaderCtx& ctx, Value<Float2> corner,
                                           Value<Float3x3> matrix, bool hasPerspective) {
  const auto transformed = matrix * ctx.construct<Float3>(corner, ctx.constant(1.0f));
  if (!hasPerspective) {
    return transformed.xy();
  }
  return transformed.xy() / transformed.z();
}

Value<Float4> QuadPerEdgeAAGeometryProcessor::onEmitSubset(EmitArgs& args,
                                                           const CoordTransform& coordTransform,
                                                           size_t index) const {
  if (subset.empty()) {
    return {};
  }
  auto& ctx = args.ctx;
  const auto bounds = ctx.attribute<Float4>(ShaderVar(subset));
  if (!bounds.valid()) {
    return {};
  }
  // The source rect is already in image space. Inset in texture pixels before normalization.
  const auto matrix = ctx.vertexUniform<Float3x3>(SubsetMatrixName(index));
  const auto transform = ctx.vertexUniform<Float4>(SubsetTransformName(index));
  const auto perspective = coordTransform.matrix.hasPerspective();
  const auto lt = TransformSubsetCorner(ctx, bounds.xy(), matrix, perspective);
  const auto rb = TransformSubsetCorner(ctx, bounds.zw(), matrix, perspective);
  auto pixels = ctx.construct<Float4>(Min(lt, rb), Max(lt, rb));
  if (coordTransform.nearest) {
    pixels = ops::RoundOutSubset(ctx, pixels);
  }
  pixels = ctx.insetSubset(pixels, ctx.splat<Float2>(ctx.constant(0.5f)));
  // A bottom-left origin reverses the Y bounds.
  const auto a = pixels.xy() * transform.xy() + transform.zw();
  const auto b = pixels.zw() * transform.xy() + transform.zw();
  const auto varying = ctx.varying<Float4>("vTexSubset_" + std::to_string(index), true);
  ctx.storeVarying(varying, ctx.construct<Float4>(Min(a, b), Max(a, b)));
  return varying;
}

}  // namespace tgfx
