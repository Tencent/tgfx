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
  if (usesFine && (fineSource == nullptr || fineRadius <= 0.0f)) {
    return nullptr;
  }
  if (!usesFine && (coarseSource == nullptr || coarseRadius <= 0.0f)) {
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
  // The lowered node reads its source off child 0 (see lowerToAOT), so the active source is the
  // one registered child either way.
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
  // The kernel reads the radius and the step.
  auto p = FParameters::declare(ctx);
  const auto radiusValue = p.Radius;
  const auto stepValue = p.Step;
  const int32_t maxRadiusInt = static_cast<int32_t>(maxRadius);
  // The text route emits one contribution form and one pack form per field, so each field carries
  // its own operator and no flag reaches the shader.
  const bool packedSource = field == GlassUDFField::Refraction && inputIsPacked;
  const bool edgeLightField = field == GlassUDFField::EdgeLight;

  // The source is emitted once per positive tent tap, so its own sampling, nested processors and
  // input semantics apply unchanged. The loop runs to maxRadius and leaves early once the tap
  // weight reaches zero, the retired text route's weight<=0 break.
  const auto zero = ctx.constant(0.0f);
  const auto one = ctx.constant(1.0f);
  auto sum = ctx.namedLocal<Float1>("glassUDFTentSum", zero);
  auto total = ctx.namedLocal<Float1>("glassUDFTentTotal", zero);
  // Keep the walk state in scalar locals. The Metal translation passes parameters a function writes
  // as non-const references, which cannot bind to vector components such as state.x.
  auto pairIndex = ctx.namedLocal<Float1>("glassUDFTentPairIndex", one);
  auto side = ctx.namedLocal<Float1>("glassUDFTentSide", one);
  ctx.forRange(
      ctx.constant(0), ctx.constant(maxRadiusInt), ctx.constant(1), "glassUDFTentIndex",
      [&](Value<Int1> i) {
        const auto index = ctx.toFloat(i);
        const auto pairValue = pairIndex.read();
        const auto sideValue = side.read();
        const auto tapValue =
            GlassUDFTentTapOp::Emit(ctx, radiusValue, pairValue, sideValue, index);
        ctx.breakWhen(GreaterThanZero(ctx.subtract(zero, tapValue.x())));
        const auto sampleCoord = texCoord + stepValue * tapValue.y();
        const auto tempColor = emitChildAt(0, ctx, sampleCoord);
        total.assign(total.read() + tapValue.x());
        sum.assign(sum.read() +
                   (packedSource
                        ? GlassUDFTentContributionPackedOp::Emit(ctx, tempColor, tapValue.x())
                        : GlassUDFTentContributionAlphaOp::Emit(ctx, tempColor, tapValue.x())));
        const auto advanced = GlassUDFTentAdvanceOp::Emit(ctx, index, pairValue, sideValue);
        pairIndex.assign(advanced.x());
        side.assign(advanced.y());
      });
  const auto result = edgeLightField
                          ? GlassUDFTentPackEdgeLightOp::Emit(ctx, sum.read() / total.read())
                          : GlassUDFTentPackFineOp::Emit(ctx, sum.read() / total.read());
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
  p.Step = {step.x, step.y};
  p.upload(fragmentUniformData);
}

void GlassUDFTentBlurFragmentProcessor::onComputeProcessorKey(BytesKey* key) const {
  key->write(maxRadius);
  key->write(static_cast<uint32_t>(inputIsPacked));
  key->write(static_cast<uint32_t>(field));
}

}  // namespace tgfx
