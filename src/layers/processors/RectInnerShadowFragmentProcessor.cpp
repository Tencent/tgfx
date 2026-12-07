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
#include "gpu/emit/UniformStruct.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float2, MaskHalfOverSigma), (Float2, ShadowHalfSize),
                    (Float4, Color))

}  // namespace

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

void RectInnerShadowFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  auto p = FParameters::declare(ir);
  const auto& maskHalf = p.MaskHalfOverSigma;
  const auto& shadowHalf = p.ShadowHalfSize;
  const auto& color = p.Color;

  const auto shadowCoord = e.perspCoord(0);
  const auto maskCoord = e.perspCoord(1);
  // Only the input alpha is consumed; the shadow color comes from the uniform.
  // TODO: Add dithering. The blurred coverage changes gradually from 1 to 0, which can quantize
  // into visible bands on an 8-bit target.

  const auto blur = ShapeBlurRectCoverageOp::Emit(ir, maskCoord, maskHalf);
  const auto inverted = e.one() - e.splat<Float4>(blur);
  const auto sdf = ShapeMaskRectSDFOp::Emit(ir, shadowCoord, shadowHalf);
  const auto maskCoverage = ShapeMaskCoverageOp::Emit(ir, sdf);
  const auto coverage = inverted * e.splat<Float4>(maskCoverage);
  e.out(color * coverage * e.inputOrWhite().aaaa());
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
