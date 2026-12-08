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
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

QuadPerEdgeAAGeometryProcessor::QuadPerEdgeAAGeometryProcessor(int width, int height, AAType aa,
                                                               std::optional<PMColor> commonColor,
                                                               std::optional<Matrix> uvMatrix,
                                                               bool hasSubset)
    : GeometryProcessor(ClassID()), width(width), height(height), aa(aa), commonColor(commonColor),
      uvMatrix(uvMatrix), hasSubset(hasSubset) {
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
  setVertexAttributes(&position, 5);
}

void QuadPerEdgeAAGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = aa == AAType::Coverage ? 1 : 0;
  flags |= commonColor.has_value() ? 2 : 0;
  flags |= uvMatrix.has_value() ? 4 : 0;
  flags |= hasSubset ? 8 : 0;
  bool hasSubsetMatrix = hasSubset && uvMatrix.has_value();
  flags |= hasSubsetMatrix ? 16 : 0;
  bytesKey->write(flags);
}

namespace {
constexpr char TEX_SUBSET_MATRIX[] = "texSubsetMatrix";
}  // namespace

PlacementPtr<QuadPerEdgeAAGeometryProcessor> QuadPerEdgeAAGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, AAType aa, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix, bool hasSubset) {
  return allocator->make<QuadPerEdgeAAGeometryProcessor>(width, height, aa, commonColor, uvMatrix,
                                                         hasSubset);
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

void QuadPerEdgeAAGeometryProcessor::onSetTransformData(UniformData* uniformData,
                                                        const CoordTransform* coordTransform,
                                                        int index) const {
  if (index == 0 && !subset.empty() && uvCoord.empty()) {
    // Subset only applies to the first image in ProgramInfo.
    uniformData->setData(TEX_SUBSET_MATRIX, coordTransform->getTotalMatrix());
  }
}

static Value<Float2> TransformSubsetCorner(const ShaderCtx& ctx, Value<Float2> corner,
                                           Value<Float3x3> matrix, bool hasPerspective) {
  const auto transformed = matrix * ctx.construct<Float3>(corner, ctx.constant(1.0f));
  if (!hasPerspective) {
    return transformed.xy();
  }
  return transformed.xy() / transformed.z();
}

void QuadPerEdgeAAGeometryProcessor::onEmitTransform(EmitArgs& args,
                                                     Value<Float3x3> transformMatrix,
                                                     bool hasPerspective, size_t index) const {
  if (index == 0 && !subset.empty()) {
    // The fallback is the transform matrix itself; only the uv-less case registers its own.
    auto matrix = transformMatrix;
    if (uvCoord.empty()) {
      matrix = args.ctx.vertexUniform<Float3x3>(TEX_SUBSET_MATRIX);
    }
    const auto subsetValue = args.ctx.attribute<Float4>(ShaderVar(subset));
    if (!subsetValue.valid()) {
      return;
    }
    const auto leftTop = TransformSubsetCorner(args.ctx, subsetValue.xy(), matrix, hasPerspective);
    const auto rightBottom =
        TransformSubsetCorner(args.ctx, subsetValue.zw(), matrix, hasPerspective);
    const auto corners = args.ctx.construct<Float4>(leftTop, rightBottom);
    const auto normalized = args.ctx.construct<Float4>(Min(corners.xy(), corners.zw()),
                                                       Max(corners.xy(), corners.zw()));
    const auto varying = args.ctx.varying<Float4>("vTexSubset", true);
    args.ctx.storeVarying(varying, normalized);
    args.ctx.publishStrictSubset(varying);
  }
}

}  // namespace tgfx
