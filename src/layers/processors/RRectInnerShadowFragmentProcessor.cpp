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

#include "layers/processors/RRectInnerShadowFragmentProcessor.h"
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/emit/UniformStruct.h"
#include "layers/processors/ShapeBlurFunctions.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float2, MaskHalfOverSigma), (Float2, MaskCornerOverSigma),
                    (Float2, ShadowHalfSize), (Float2, ShadowCornerRadius), (Float4, Color))

}  // namespace

RRectInnerShadowFragmentProcessor::RRectInnerShadowFragmentProcessor(
    const Point& shadowHalfSize, const Point& shadowCornerRadius, const Point& maskHalfOverSigma,
    const Point& maskCornerOverSigma, PMColor color, const Matrix& shadowCoordMatrix,
    const Matrix& maskCoordMatrix, int quadratureCount)
    : FragmentProcessor(ClassID()), shadowHalfSize(shadowHalfSize),
      shadowCornerRadius(shadowCornerRadius), maskHalfOverSigma(maskHalfOverSigma),
      maskCornerOverSigma(maskCornerOverSigma), color(color), quadratureCount(quadratureCount),
      shadowCoordTransform(shadowCoordMatrix), maskCoordTransform(maskCoordMatrix) {
  addCoordTransform(&shadowCoordTransform);
  addCoordTransform(&maskCoordTransform);
}

void RRectInnerShadowFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  // Geometry and color are uniforms, so they do not affect the program. The quadrature count is
  // baked into the shader source, so instances differing in it need separate programs.
  bytesKey->write(static_cast<uint32_t>(quadratureCount));
}

PlacementPtr<FragmentProcessor> RRectInnerShadowFragmentProcessor::Make(
    BlockAllocator* allocator, const Point& shadowHalfSize, const Point& shadowCornerRadius,
    const Point& maskHalfOverSigma, const Point& maskCornerOverSigma, PMColor color,
    const Matrix& shadowCoordMatrix, const Matrix& maskCoordMatrix) {
  DEBUG_ASSERT(shadowHalfSize.x > 0.0f && shadowHalfSize.y > 0.0f && maskHalfOverSigma.x > 0.0f &&
               maskHalfOverSigma.y > 0.0f && shadowCornerRadius.x <= shadowHalfSize.x &&
               shadowCornerRadius.y <= shadowHalfSize.y &&
               maskCornerOverSigma.x <= maskHalfOverSigma.x &&
               maskCornerOverSigma.y <= maskHalfOverSigma.y);
  return allocator->make<RRectInnerShadowFragmentProcessor>(
      shadowHalfSize, shadowCornerRadius, maskHalfOverSigma, maskCornerOverSigma, color,
      shadowCoordMatrix, maskCoordMatrix, GetRRectBlurQuadratureCount(maskCornerOverSigma));
}

void RRectInnerShadowFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  const bool highQuadrature = quadratureCount >= 8;
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  auto p = FParameters::declare(ir);
  const auto& maskHalf = p.MaskHalfOverSigma;
  const auto& maskCorner = p.MaskCornerOverSigma;
  const auto& shadowHalf = p.ShadowHalfSize;
  const auto& shadowCorner = p.ShadowCornerRadius;
  const auto& color = p.Color;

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

void RRectInnerShadowFragmentProcessor::onSetData(UniformData*,
                                                  UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.MaskHalfOverSigma = {maskHalfOverSigma.x, maskHalfOverSigma.y};
  p.MaskCornerOverSigma = {maskCornerOverSigma.x, maskCornerOverSigma.y};
  p.ShadowHalfSize = {shadowHalfSize.x, shadowHalfSize.y};
  p.ShadowCornerRadius = {shadowCornerRadius.x, shadowCornerRadius.y};
  p.Color = {color.red, color.green, color.blue, color.alpha};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
