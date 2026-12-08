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

#include "layers/processors/RectInnerShadowFragmentProcessor.h"
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {

RectInnerShadowFragmentProcessor::RectInnerShadowFragmentProcessor(const Point& shadowHalfSize,
                                                                   const Point& maskHalfOverSigma,
                                                                   PMColor color,
                                                                   const Matrix& shadowCoordMatrix,
                                                                   const Matrix& maskCoordMatrix)
    : FragmentProcessor(ClassID()), shadowHalfSize(shadowHalfSize),
      maskHalfOverSigma(maskHalfOverSigma), color(color), shadowCoordTransform(shadowCoordMatrix),
      maskCoordTransform(maskCoordMatrix) {
  addCoordTransform(&shadowCoordTransform);
  addCoordTransform(&maskCoordTransform);
}

PlacementPtr<FragmentProcessor> RectInnerShadowFragmentProcessor::Make(
    BlockAllocator* allocator, const Point& shadowHalfSize, const Point& maskHalfOverSigma,
    PMColor color, const Matrix& shadowCoordMatrix, const Matrix& maskCoordMatrix) {
  DEBUG_ASSERT(shadowHalfSize.x > 0.0f && shadowHalfSize.y > 0.0f && maskHalfOverSigma.x > 0.0f &&
               maskHalfOverSigma.y > 0.0f);
  return allocator->make<RectInnerShadowFragmentProcessor>(shadowHalfSize, maskHalfOverSigma, color,
                                                           shadowCoordMatrix, maskCoordMatrix);
}

Value<Float4> RectInnerShadowFragmentProcessor::emitCode(ShaderCtx& ctx) const {
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  auto p = FParameters::declare(ctx);
  const auto& maskHalf = p.MaskHalfOverSigma;
  const auto& shadowHalf = p.ShadowHalfSize;
  const auto& color = p.Color;

  const auto shadowCoord = ctx.perspCoord(0);
  const auto maskCoord = ctx.perspCoord(1);
  // Only the input alpha is consumed; the shadow color comes from the uniform.
  // TODO: Add dithering. The blurred coverage changes gradually from 1 to 0, which can quantize
  // into visible bands on an 8-bit target.

  const auto blur = ShapeBlurRectCoverageOp::Emit(ctx, maskCoord, maskHalf);
  const auto sdf = ShapeMaskRectSDFOp::Emit(ctx, shadowCoord, shadowHalf);
  const auto mask = ShapeMaskCoverageOp::Emit(ctx, sdf);
  // Both coverage terms stay scalars: the blurred coverage inverted, times the shape mask.
  const auto inverted = ctx.constant(1.0f) - blur;
  const auto coverage = inverted * mask;
  return color * coverage * ctx.inputOrWhite().a();
}

void RectInnerShadowFragmentProcessor::onSetData(UniformData*,
                                                 UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.MaskHalfOverSigma = {maskHalfOverSigma.x, maskHalfOverSigma.y};
  p.ShadowHalfSize = {shadowHalfSize.x, shadowHalfSize.y};
  p.Color = {color.red, color.green, color.blue, color.alpha};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
