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

#include "GLSLRectBlurFragmentProcessor.h"
#include "GeneratedOperators.h"
#include "core/utils/Log.h"

namespace tgfx {

PlacementPtr<FragmentProcessor> RectBlurFragmentProcessor::Make(BlockAllocator* allocator,
                                                                const Point& halfSizeOverSigma,
                                                                PMColor color,
                                                                const Matrix& coordMatrix) {
  DEBUG_ASSERT(halfSizeOverSigma.x > 0.0f && halfSizeOverSigma.y > 0.0f);
  return allocator->make<GLSLRectBlurFragmentProcessor>(halfSizeOverSigma, color, coordMatrix);
}

GLSLRectBlurFragmentProcessor::GLSLRectBlurFragmentProcessor(const Point& halfSizeOverSigma,
                                                             PMColor color,
                                                             const Matrix& coordMatrix)
    : RectBlurFragmentProcessor(halfSizeOverSigma, color, coordMatrix) {
}

void GLSLRectBlurFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  const auto halfSizeOverSigmaValue =
      args.irBuilder->AddOpUniform("HalfSizeOverSigma", SLType::Float2, ShaderStage::Fragment);
  const auto colorValue =
      args.irBuilder->AddOpUniform("Color", SLType::Float4, ShaderStage::Fragment);

  // Only the input alpha is consumed; the shadow color comes from the uniform.
  // TODO: Add dithering. The blurred coverage changes gradually from 1 to 0, which can quantize
  // into visible bands on an 8-bit target.

  if (args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("output value");
    return;
  }
  auto ir = args.irBuilder;
  const auto coord = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  const auto halfSize = halfSizeOverSigmaValue;
  const auto coverage = ShapeBlurRectCoverageOp::Emit(ir, coord, halfSize);
  const auto color = colorValue;
  // A chain head has no input color; the text route treats that as white, so the IR names the
  // same constant.
  ValueID inputValue = args.inputValue;
  if (inputValue == INVALID_VALUE_ID) {
    const auto one = ir->CreateConstant(1.0f);
    inputValue = ir->CreateConstruct(SLType::Float4, {one, one, one, one});
  }
  const auto coverageVec =
      ir->CreateConstruct(SLType::Float4, {coverage, coverage, coverage, coverage});
  const auto scaled = ir->CreateBinary(IRBinaryOp::Mul, color, coverageVec);
  const auto inputAlpha = ir->CreateSwizzle(inputValue, "aaaa");
  const auto result = ir->CreateBinary(IRBinaryOp::Mul, scaled, inputAlpha);
  ir->StoreOutput(args.outputValue, result);
}

void GLSLRectBlurFragmentProcessor::onSetData(UniformData*,
                                              UniformData* fragmentUniformData) const {
  fragmentUniformData->setData("HalfSizeOverSigma",
                               std::array<float, 2>{halfSizeOverSigma.x, halfSizeOverSigma.y});
  fragmentUniformData->setData(
      "Color", std::array<float, 4>{color.red, color.green, color.blue, color.alpha});
}
}  // namespace tgfx
