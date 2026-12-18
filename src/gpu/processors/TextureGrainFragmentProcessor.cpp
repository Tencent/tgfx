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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/processors/TextureGrainFragmentProcessor.h"
#include <cmath>
#include <limits>
#include "gpu/emit/OpValue.h"

namespace tgfx {

TextureGrainFragmentProcessor::TextureGrainFragmentProcessor(
    PlacementPtr<FragmentProcessor> displacedSource,
    PlacementPtr<FragmentProcessor> unshiftedSource,
    PlacementPtr<FragmentProcessor> attenuatedSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly)
    : FragmentProcessor(ClassID()), params(params), sourceAlphaOnly(sourceAlphaOnly) {
  registerChildProcessor(std::move(displacedSource));
  if (unshiftedSource != nullptr) {
    registerChildProcessor(std::move(unshiftedSource));
  }
  if (attenuatedSource != nullptr) {
    registerChildProcessor(std::move(attenuatedSource));
  }
  registerChildProcessor(std::move(noise));
}

bool TextureGrainFragmentProcessor::ComputeOffsetBasis(const Matrix& sourceToTexture,
                                                       const Matrix& surfaceToSource,
                                                       TextureGrainOffsetBasis* offsetBasis) {
  if (offsetBasis == nullptr) {
    return false;
  }
  // The basis is a direction-only transform. Large affine translations in tiled source images can
  // otherwise round through inverse composition before the unit displacement is recovered.
  auto sourceScaleX = surfaceToSource.getScaleX();
  auto sourceSkewY = surfaceToSource.getSkewY();
  auto sourceSkewX = surfaceToSource.getSkewX();
  auto sourceScaleY = surfaceToSource.getScaleY();
  auto determinant = sourceScaleX * sourceScaleY - sourceSkewX * sourceSkewY;
  if (!std::isfinite(determinant) || std::abs(determinant) <= std::numeric_limits<float>::min()) {
    return false;
  }
  auto invSource00 = sourceScaleY / determinant;
  auto invSource01 = -sourceSkewX / determinant;
  auto invSource10 = -sourceSkewY / determinant;
  auto invSource11 = sourceScaleX / determinant;
  auto textureScaleX = sourceToTexture.getScaleX();
  auto textureSkewY = sourceToTexture.getSkewY();
  auto textureSkewX = sourceToTexture.getSkewX();
  auto textureScaleY = sourceToTexture.getScaleY();
  offsetBasis->x = Point::Make(textureScaleX * invSource00 + textureSkewX * invSource10,
                               textureSkewY * invSource00 + textureScaleY * invSource10);
  offsetBasis->y = Point::Make(textureScaleX * invSource01 + textureSkewX * invSource11,
                               textureSkewY * invSource01 + textureScaleY * invSource11);
  return std::isfinite(offsetBasis->x.x) && std::isfinite(offsetBasis->x.y) &&
         std::isfinite(offsetBasis->y.x) && std::isfinite(offsetBasis->y.y);
}

void TextureGrainFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = 0;
  if (params.preserveInputAlpha) {
    flags |= 1;
  }
  if (sourceAlphaOnly) {
    flags |= 2;
  }
  bytesKey->write(flags);
}

PlacementPtr<TextureGrainFragmentProcessor> TextureGrainFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> displacedSource,
    PlacementPtr<FragmentProcessor> unshiftedSource,
    PlacementPtr<FragmentProcessor> attenuatedSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly) {
  if (allocator == nullptr || displacedSource == nullptr || noise == nullptr ||
      params.preserveInputAlpha != (unshiftedSource != nullptr) ||
      params.preserveInputAlpha != (attenuatedSource != nullptr)) {
    return nullptr;
  }
  return allocator->make<TextureGrainFragmentProcessor>(
      std::move(displacedSource), std::move(unshiftedSource), std::move(attenuatedSource),
      std::move(noise), params, sourceAlphaOnly);
}

Value<Float4> TextureGrainFragmentProcessor::emitCode(ShaderCtx& ctx) const {
  auto p = FParameters::declare(ctx);

  // Every child reads solid white rather than the parent's input: the paint's modulation belongs to
  // this processor's own output, so a child that multiplied by it would square the alpha.
  const auto white = ctx.one();

  DEBUG_ASSERT(numChildProcessors() == (params.preserveInputAlpha ? 4 : 2));
  auto noiseIndex = numChildProcessors() - 1;
  const auto noiseColor = emitChild(noiseIndex, ctx, white);

  // The noise's own red and green channels scale the radius into a per-axis offset, and the child's
  // coordinate moves by the sum of the two scaled axes. The child keeps its own transform, so the
  // override carries that coordinate plus the offset rather than replacing it.
  const auto grainOffset = p.Radius * noiseColor.xy();
  const auto childOffset = grainOffset.x() * p.OffsetX + grainOffset.y() * p.OffsetY;

  const auto input = ctx.inputOrWhite();
  const auto displaced = emitChildAt(0, ctx, ctx.childProjectedCoord(0, 0) + childOffset, white);
  if (!params.preserveInputAlpha) {
    return sourceAlphaOnly ? displaced.a() * input : displaced * input.a();
  }

  // The displaced, unshifted and attenuated samples use separate child instances because emitting
  // one child twice would re-declare its uniforms under the same mangled names.
  const auto unshifted = emitChild(1, ctx, white);
  const auto alphaFactor = Math<Float1>(IRMathOp::Pow, unshifted.a(), ctx.constant(0.2f)) *
                           Math<Float1>(IRMathOp::Pow, displaced.a(), ctx.constant(0.2f));
  const auto attenuated =
      emitChildAt(2, ctx, ctx.childProjectedCoord(2, 0) + childOffset * alphaFactor, white);
  // Keep this path single-exit: Vulkan needs the downstream xfer stage to write transparent
  // fragments instead of returning from main with an undefined fragment output.
  // The unshifted alpha is preserved while the color converges to the unshifted sample as the
  // attenuated displacement becomes transparent.
  const auto originalAlpha = Max(unshifted.a(), ctx.constant(0.000001f));
  const auto visibility =
      Math<Float1>(IRMathOp::SmoothStep, ctx.constant(0.0f), originalAlpha, attenuated.a());
  const auto originalColor = unshifted.rgb() / originalAlpha;
  const auto attenuatedColor = attenuated.rgb() / Max(attenuated.a(), ctx.constant(0.000001f));
  const auto finalColor = Math<Float3>(IRMathOp::Mix, originalColor, attenuatedColor, visibility);
  const auto finalPremul = Min(finalColor * unshifted.a(), ctx.splat<Float3>(unshifted.a()));
  const auto final = ctx.construct<Float4>(finalPremul, unshifted.a());
  return sourceAlphaOnly ? final.a() * input : final * input.a();
}

void TextureGrainFragmentProcessor::onSetData(UniformData*,
                                              UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.Radius = params.radius * params.sourcePixelsPerLayerUnit;

  auto displacedProcessor = childProcessor(0);
  auto noiseProcessor = childProcessor(numChildProcessors() - 1);
  DEBUG_ASSERT(displacedProcessor->numCoordTransforms() == 1 &&
               noiseProcessor->numCoordTransforms() == 1);
  // The basis is a direction-only transform, which keeps a large tiled translation from rounding
  // through the inverse composition before the unit displacement is recovered.
  TextureGrainOffsetBasis offsetBasis = {};
  [[maybe_unused]] auto validBasis =
      ComputeOffsetBasis(displacedProcessor->coordTransform(0)->getTotalMatrix(),
                         noiseProcessor->coordTransform(0)->getTotalMatrix(), &offsetBasis);
  DEBUG_ASSERT(validBasis);
  p.OffsetX = {offsetBasis.x.x, offsetBasis.x.y};
  p.OffsetY = {offsetBasis.y.x, offsetBasis.y.y};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
