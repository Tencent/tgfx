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

#include "layers/processors/GlassUDFTentBlurFragmentProcessor.h"
#include <algorithm>
#include <cmath>
#include "GeneratedOps.gen.h"
#include "gpu/processors/ChildCoordTransform.h"

namespace tgfx {

PlacementPtr<FragmentProcessor> GlassUDFTentBlurFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> fineSource,
    PlacementPtr<FragmentProcessor> coarseSource, float fineRadius, float coarseRadius,
    GlassUDFBlurDirection direction, int maxRadius, bool inputIsPacked, GlassUDFField field) {
  if (allocator == nullptr) {
    return nullptr;
  }
  bool usesFine = field == GlassUDFField::Refraction;
  if (usesFine && (fineSource == nullptr || !std::isfinite(fineRadius) || fineRadius <= 0.0f)) {
    return nullptr;
  }
  if (!usesFine &&
      (coarseSource == nullptr || !std::isfinite(coarseRadius) || coarseRadius <= 0.0f)) {
    return nullptr;
  }
  if (maxRadius < 1) {
    return nullptr;
  }
  return allocator->make<GlassUDFTentBlurFragmentProcessor>(
      std::move(fineSource), std::move(coarseSource), fineRadius, coarseRadius, direction,
      maxRadius, inputIsPacked, field);
}

GlassUDFTentBlurFragmentProcessor::GlassUDFTentBlurFragmentProcessor(
    PlacementPtr<FragmentProcessor> fineSource, PlacementPtr<FragmentProcessor> coarseSource,
    float fineRadius, float coarseRadius, GlassUDFBlurDirection direction, int maxRadius,
    bool inputIsPacked, GlassUDFField field)
    : FragmentProcessor(ClassID()), fineRadius(fineRadius), coarseRadius(coarseRadius),
      direction(direction), maxRadius(maxRadius), inputIsPacked(inputIsPacked), field(field) {
  // emitCode reads its source off child 0, so the field decides which of the two sources is
  // registered as that child.
  if (field == GlassUDFField::EdgeLight) {
    registerChildProcessor(std::move(coarseSource));
  } else {
    registerChildProcessor(std::move(fineSource));
  }
}

Value<Float4> GlassUDFTentBlurFragmentProcessor::emitCode(ShaderCtx& ctx) const {
  const auto* child = childProcessor(0);
  if (child == nullptr) {
    ctx.fail("the UDF tent blur has no source");
    return Value<Float4>();
  }
  const auto texCoord = ctx.childCoord(0, 0);
  if (!texCoord.valid()) {
    ctx.fail("the UDF tent blur source has no coordinate");
    return Value<Float4>();
  }
  auto p = FParameters::declare(ctx);
  const bool packedSource = field == GlassUDFField::Refraction && inputIsPacked;
  const bool edgeLightField = field == GlassUDFField::EdgeLight;

  // Only positive-weight taps reach the child. Accumulate the weighted sum and total weight.
  const auto zero = ctx.constant(0.0f);
  struct AccumulateTap {
    const GlassUDFTentBlurFragmentProcessor& blur;
    ShaderCtx& ctx;
    decltype(p)& params;
    Value<Float2> texCoord;
    bool packedSource;
    Value<Float2> operator()(Value<Int1> i, Value<Float2> state) const {
      const auto tapValue = ops::GlassUDFTentTap(ctx, params.Radius, ctx.toFloat(i));
      const auto sampleCoord = texCoord + params.Step * tapValue.y();
      const auto tempColor = blur.emitChildAt(0, ctx, sampleCoord);
      const auto contribution =
          packedSource ? ops::GlassUDFTentContributionPacked(ctx, tempColor, tapValue.x())
                       : ops::GlassUDFTentContributionAlpha(ctx, tempColor, tapValue.x());
      return state + ctx.construct<Float2>(contribution, tapValue.x());
    }
  };
  const auto resultState = ctx.fold(ctx.constant(0), p.LastTap, ctx.construct<Float2>(zero, zero),
                                    AccumulateTap{*this, ctx, p, texCoord, packedSource});
  const auto normalized = resultState.x() / resultState.y();
  const auto result = edgeLightField ? ops::GlassUDFTentPackEdgeLight(ctx, normalized)
                                     : ops::GlassUDFTentPackFine(ctx, normalized);
  if (!result.valid()) {
    ctx.fail("the UDF tent blur result could not be packed");
  }
  return result;
}

void GlassUDFTentBlurFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                  UniformData* fragmentUniformData) const {
  auto transform = GetChildCoordTransform(childProcessor(0), "GlassUDFTentBlurFragmentProcessor");
  if (transform == nullptr) {
    return;
  }
  Point stepVectors[] = {{0, 0}, {1, 0}};
  if (direction == GlassUDFBlurDirection::Vertical) {
    stepVectors[1] = {0, 1};
  }
  auto matrix = transform->getTotalMatrix();
  matrix.mapPoints(stepVectors, 2);
  Point step = stepVectors[1] - stepVectors[0];
  FParameters p = {};
  p.Radius = field == GlassUDFField::Refraction ? fineRadius : coarseRadius;
  // Each odd distance strictly below the radius adds two taps after the center.
  const auto pairs = std::ceil((static_cast<double>(p.Radius) - 1.0) * 0.5);
  p.LastTap = static_cast<int32_t>(std::clamp(2.0 * pairs, 0.0, static_cast<double>(maxRadius)));
  p.Step = {step.x, step.y};
  p.upload(fragmentUniformData);
}

void GlassUDFTentBlurFragmentProcessor::onComputeProcessorKey(BytesKey* key) const {
  key->write(maxRadius);
  key->write(static_cast<uint32_t>(inputIsPacked));
  key->write(static_cast<uint32_t>(field));
}

}  // namespace tgfx
