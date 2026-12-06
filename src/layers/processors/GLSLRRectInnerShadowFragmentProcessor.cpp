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

#include "GLSLRRectInnerShadowFragmentProcessor.h"
#include "GLSLShapeBlurFunctions.h"
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {
namespace {
constexpr char MASK_HALF_OVER_SIGMA[] = "MaskHalfOverSigma";
constexpr char MASK_CORNER_OVER_SIGMA[] = "MaskCornerOverSigma";
constexpr char SHADOW_HALF_SIZE[] = "ShadowHalfSize";
constexpr char SHADOW_CORNER_RADIUS[] = "ShadowCornerRadius";
}  // namespace

PlacementPtr<FragmentProcessor> RRectInnerShadowFragmentProcessor::Make(
    BlockAllocator* allocator, const Point& shadowHalfSize, const Point& shadowCornerRadius,
    const Point& maskHalfOverSigma, const Point& maskCornerOverSigma, PMColor color,
    const Matrix& shadowCoordMatrix, const Matrix& maskCoordMatrix) {
  DEBUG_ASSERT(shadowHalfSize.x > 0.0f && shadowHalfSize.y > 0.0f && maskHalfOverSigma.x > 0.0f &&
               maskHalfOverSigma.y > 0.0f && shadowCornerRadius.x <= shadowHalfSize.x &&
               shadowCornerRadius.y <= shadowHalfSize.y &&
               maskCornerOverSigma.x <= maskHalfOverSigma.x &&
               maskCornerOverSigma.y <= maskHalfOverSigma.y);
  return allocator->make<GLSLRRectInnerShadowFragmentProcessor>(
      shadowHalfSize, shadowCornerRadius, maskHalfOverSigma, maskCornerOverSigma, color,
      shadowCoordMatrix, maskCoordMatrix, GetRRectBlurQuadratureCount(maskCornerOverSigma));
}

GLSLRRectInnerShadowFragmentProcessor::GLSLRRectInnerShadowFragmentProcessor(
    const Point& shadowHalfSize, const Point& shadowCornerRadius, const Point& maskHalfOverSigma,
    const Point& maskCornerOverSigma, PMColor color, const Matrix& shadowCoordMatrix,
    const Matrix& maskCoordMatrix, int quadratureCount)
    : RRectInnerShadowFragmentProcessor(shadowHalfSize, shadowCornerRadius, maskHalfOverSigma,
                                        maskCornerOverSigma, color, shadowCoordMatrix,
                                        maskCoordMatrix, quadratureCount) {
}

void GLSLRRectInnerShadowFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  const bool highQuadrature = quadratureCount >= 8;
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  const auto maskHalf = FragmentUniform<Float2>(ir, MASK_HALF_OVER_SIGMA);
  const auto maskCorner = FragmentUniform<Float2>(ir, MASK_CORNER_OVER_SIGMA);
  const auto shadowHalf = FragmentUniform<Float2>(ir, SHADOW_HALF_SIZE);
  const auto shadowCorner = FragmentUniform<Float2>(ir, SHADOW_CORNER_RADIUS);
  const auto color = FragmentUniform<Float4>(ir, COLOR);

  const auto shadowCoord = e.perspCoord(0);
  const auto maskCoord = e.perspCoord(1);
  // Only the input alpha is consumed; the shadow color comes from the uniform.
  // TODO: Add dithering. The blurred coverage changes gradually from 1 to 0, which can quantize
  // into visible bands on an 8-bit target.

  const auto blur = highQuadrature
                        ? ShapeBlurRRectCoverageHighOp::Emit(ir, maskCoord, maskHalf, maskCorner)
                        : ShapeBlurRRectCoverageLowOp::Emit(ir, maskCoord, maskHalf, maskCorner);
  const auto inverted = e.one() - e.splat<Float4>(blur);
  const auto sdf = ShapeMaskRRectSDFOp::Emit(ir, shadowCoord, shadowHalf, shadowCorner);
  const auto maskCoverage = ShapeMaskCoverageOp::Emit(ir, sdf);
  const auto coverage = inverted * e.splat<Float4>(maskCoverage);
  e.out(color * coverage * e.inputOrWhite().aaaa());
}

void GLSLRRectInnerShadowFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(MASK_HALF_OVER_SIGMA,
                               std::array<float, 2>{maskHalfOverSigma.x, maskHalfOverSigma.y});
  fragmentUniformData->setData(MASK_CORNER_OVER_SIGMA,
                               std::array<float, 2>{maskCornerOverSigma.x, maskCornerOverSigma.y});
  fragmentUniformData->setData(SHADOW_HALF_SIZE,
                               std::array<float, 2>{shadowHalfSize.x, shadowHalfSize.y});
  fragmentUniformData->setData(SHADOW_CORNER_RADIUS,
                               std::array<float, 2>{shadowCornerRadius.x, shadowCornerRadius.y});
  fragmentUniformData->setData(
      COLOR, std::array<float, 4>{color.red, color.green, color.blue, color.alpha});
}
}  // namespace tgfx
