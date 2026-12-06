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

#include "GLSLRectInnerShadowFragmentProcessor.h"
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {
namespace {
constexpr char MASK_HALF_OVER_SIGMA[] = "MaskHalfOverSigma";
constexpr char SHADOW_HALF_SIZE[] = "ShadowHalfSize";
}  // namespace

PlacementPtr<FragmentProcessor> RectInnerShadowFragmentProcessor::Make(
    BlockAllocator* allocator, const Point& shadowHalfSize, const Point& maskHalfOverSigma,
    PMColor color, const Matrix& shadowCoordMatrix, const Matrix& maskCoordMatrix) {
  DEBUG_ASSERT(shadowHalfSize.x > 0.0f && shadowHalfSize.y > 0.0f && maskHalfOverSigma.x > 0.0f &&
               maskHalfOverSigma.y > 0.0f);
  return allocator->make<GLSLRectInnerShadowFragmentProcessor>(
      shadowHalfSize, maskHalfOverSigma, color, shadowCoordMatrix, maskCoordMatrix);
}

GLSLRectInnerShadowFragmentProcessor::GLSLRectInnerShadowFragmentProcessor(
    const Point& shadowHalfSize, const Point& maskHalfOverSigma, PMColor color,
    const Matrix& shadowCoordMatrix, const Matrix& maskCoordMatrix)
    : RectInnerShadowFragmentProcessor(shadowHalfSize, maskHalfOverSigma, color, shadowCoordMatrix,
                                       maskCoordMatrix) {
}

void GLSLRectInnerShadowFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  const auto maskHalf = FragmentUniform<Float2>(ir, MASK_HALF_OVER_SIGMA);
  const auto shadowHalf = FragmentUniform<Float2>(ir, SHADOW_HALF_SIZE);
  const auto color = FragmentUniform<Float4>(ir, COLOR);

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

void GLSLRectInnerShadowFragmentProcessor::onSetData(UniformData*,
                                                     UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(MASK_HALF_OVER_SIGMA,
                               std::array<float, 2>{maskHalfOverSigma.x, maskHalfOverSigma.y});
  fragmentUniformData->setData(SHADOW_HALF_SIZE,
                               std::array<float, 2>{shadowHalfSize.x, shadowHalfSize.y});
  fragmentUniformData->setData(
      COLOR, std::array<float, 4>{color.red, color.green, color.blue, color.alpha});
}
}  // namespace tgfx
