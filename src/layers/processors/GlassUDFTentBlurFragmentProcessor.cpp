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
#include "gpu/processors/TiledTextureEffect.h"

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
  const int32_t refractionPacked = (field == GlassUDFField::Refraction && inputIsPacked) ? 1 : 0;
  const int32_t edgeLight = field == GlassUDFField::EdgeLight ? 1 : 0;
  // The number of positive-weight merged taps is a processor constant. A backend that requires
  // uniform control flow uses it as the loop bound, reproducing the text route's weight<=0 break
  // without placing a texture read after a data-dependent exit.
  const float radius = field == GlassUDFField::Refraction ? fineRadius : coarseRadius;
  const int positiveTaps = 1 + 2 * std::max(0, static_cast<int>(std::ceil((radius - 1.0f) / 2.0f)));
  const int lastTap = std::min(maxRadius, positiveTaps - 1);

  // A source the shared kernel can describe keeps the direct path: one sampler, no nested child, and
  // a plain or tiled read whose every pass the kernel carries. Its read swizzle travels as one mode
  // constant, so alpha-only and channel-swizzled formats keep the child effect's meaning.
  const auto sampler = ctx.childSamplerHandle(0, 0);
  const bool singleSampler = sampler.isValid() && !ctx.childSamplerHandle(0, 1).isValid();
  if (child->numChildProcessors() == 0 && singleSampler) {
    auto childScope = ctx.processorScope(child);
    FragmentProcessor::TiledReadDescription tiled = {};
    if (child->describeTiledRead(ctx, sampler, &tiled)) {
      const bool plainRead = tiled.plainRead;
      const auto one = ctx.constant(1.0f);
      const auto one2 = ctx.splat<Float2>(one);
      const auto zero4 = ctx.zero();
      // Only the uniforms the sampling mode uses are registered (a clamp-to-border read registers no
      // subset, a repeat read no clamp); the kernel leaves the unused slots alone, so they carry
      // zeros. A plain read registers none of them.
      const auto subsetValue = tiled.subset.valid() ? tiled.subset : zero4;
      const auto clampValue = tiled.clamp.valid() ? tiled.clamp : zero4;
      const auto dimensionValue = tiled.dimensions.valid() ? tiled.dimensions : one2;
      // The two passes the kernel runs per merged tap: the seam blend for the linear repeat modes
      // and the border pass for the linear border modes only.
      const int32_t seamBlend = tiled.seamBlend ? 1 : 0;
      const int32_t borderPass = tiled.borderPass ? 1 : 0;
      const auto result =
          ctx.requiresUniformControlFlow()
              ? GlassUDFTentBlurUniformOp::Emit(
                    ctx, ctx.samplerOf(sampler), texCoord, radiusValue, stepValue, lastTap,
                    refractionPacked, edgeLight, plainRead ? 0 : 1,
                    static_cast<int32_t>(tiled.shaderModeX),
                    static_cast<int32_t>(tiled.shaderModeY), subsetValue, clampValue,
                    dimensionValue, seamBlend, borderPass, ctx.samplerReadSwizzleMode(sampler))
              : GlassUDFTentBlurOp::Emit(ctx, ctx.samplerOf(sampler), texCoord, radiusValue,
                                         stepValue, maxRadiusInt, refractionPacked, edgeLight,
                                         plainRead ? 0 : 1, static_cast<int32_t>(tiled.shaderModeX),
                                         static_cast<int32_t>(tiled.shaderModeY), subsetValue,
                                         clampValue, dimensionValue, seamBlend, borderPass,
                                         ctx.samplerReadSwizzleMode(sampler));
      if (!result.valid()) {
        ctx.fail("the UDF tent blur call could not be recorded");
      }
      return result;
    }
  }

  // Every other source keeps the retired text route's contract: emit the child once per positive
  // tent tap so its own sampling, nested processors and input semantics apply unchanged. The tap
  // count computed above reproduces the text route's weight<=0 break without adding a control-flow
  // statement to the IR.
  const auto zero = ctx.constant(0.0f);
  const auto one = ctx.constant(1.0f);
  auto sum = ctx.namedLocal<Float1>("glassUDFTentSum", zero);
  auto total = ctx.namedLocal<Float1>("glassUDFTentTotal", zero);
  // Keep the walk state in scalar locals. The Metal translation passes parameters a function writes
  // as non-const references, which cannot bind to vector components such as state.x.
  auto pairIndex = ctx.namedLocal<Float1>("glassUDFTentPairIndex", one);
  auto side = ctx.namedLocal<Float1>("glassUDFTentSide", one);
  {
    auto tap =
        ctx.forRange(ctx.constant(0), ctx.constant(lastTap), ctx.constant(1), "glassUDFTentIndex");
    const auto index = ctx.toFloat(tap.counter());
    const auto pairValue = pairIndex.read();
    const auto sideValue = side.read();
    const auto tapValue = GlassUDFTentTapOp::Emit(ctx, radiusValue, pairValue, sideValue, index);
    const auto sampleCoord = texCoord + stepValue * tapValue.y();
    const auto tempColor = emitChildAt(0, ctx, sampleCoord);
    total.assign(total.read() + tapValue.x());
    sum.assign(sum.read() +
               GlassUDFTentContributionOp::Emit(ctx, tempColor, tapValue.x(), refractionPacked));
    const auto advanced = GlassUDFTentAdvanceOp::Emit(ctx, index, pairValue, sideValue);
    pairIndex.assign(advanced.x());
    side.assign(advanced.y());
  }
  const auto result = GlassUDFTentPackOp::Emit(ctx, sum.read() / total.read(), edgeLight);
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
  key->write(static_cast<uint32_t>(field));
  key->write(static_cast<uint32_t>(inputIsPacked));
  // The generic per-tap fallback derives its constant loop bound from the radius, so two radii can
  // no longer share one program the way the uniform-radius optimized kernel does.
  key->write(fineRadius);
  key->write(coarseRadius);
  key->write(static_cast<uint32_t>(direction));
}

}  // namespace tgfx
