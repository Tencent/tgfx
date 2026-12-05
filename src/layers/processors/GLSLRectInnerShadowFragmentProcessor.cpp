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
#include "core/utils/Log.h"
#include "gpu/ShaderBindingLayout.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/ShapeBlurRectCoverageOp.h"
#include "gpu/ops/ShapeMaskCoverageOp.h"
#include "gpu/ops/ShapeMaskRectSDFOp.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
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
  auto fragBuilder = args.fragBuilder;

  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  const auto maskHalfOverSigmaValue = FragmentUniform<Float2>(args.irBuilder, MASK_HALF_OVER_SIGMA);
  const auto shadowHalfSizeValue = FragmentUniform<Float2>(args.irBuilder, SHADOW_HALF_SIZE);
  const auto colorValue = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);

  const auto shadowCoord = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  const auto maskCoord = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[1]);
  // Only the input alpha is consumed; the shadow color comes from the uniform.
  // TODO: Add dithering. The blurred coverage changes gradually from 1 to 0, which can quantize
  // into visible bands on an 8-bit target.

  if (args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("output value");
    return;
  }
  auto ir = args.irBuilder;
  const auto maskHalf = maskHalfOverSigmaValue;
  const auto shadowHalf = shadowHalfSizeValue;
  const auto blur =
      ShapeBlurRectCoverageOp::Emit(ir, Value<Float2>::Make(ir, maskCoord), maskHalf).id();
  const auto oneVec = ConstantVec4(ir, 1.0f);
  const auto blurVec = ir->CreateConstruct(SLType::Float4, {blur, blur, blur, blur});
  const auto inverted = ir->CreateBinary(IRBinaryOp::Sub, oneVec, blurVec);
  const auto sdf = ShapeMaskRectSDFOp::Emit(ir, Value<Float2>::Make(ir, shadowCoord), shadowHalf);
  const auto maskCoverage = ShapeMaskCoverageOp::Emit(ir, sdf).id();
  const auto maskCoverageVec =
      ir->CreateConstruct(SLType::Float4, {maskCoverage, maskCoverage, maskCoverage, maskCoverage});
  const auto coverage = Mul(ir, inverted, maskCoverageVec);
  const auto color = colorValue;
  // A chain head has no input color; the text route treats that as white, so the IR names the
  // same constant.
  ValueID inputValue = args.inputValue;
  if (inputValue == INVALID_VALUE_ID) {
    inputValue = ConstantVec4(ir, 1.0f);
  }
  const auto scaled = Mul(ir, color, coverage);
  const auto inputAlpha = ir->CreateSwizzle(inputValue, "aaaa");
  const auto result = Mul(ir, scaled, inputAlpha);
  ir->StoreOutput(args.outputValue, result);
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
