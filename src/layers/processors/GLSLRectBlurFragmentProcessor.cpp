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
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {
namespace {
constexpr char HALF_SIZE_OVER_SIGMA[] = "HalfSizeOverSigma";
}  // namespace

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
  auto& e = args.emit;
  auto* ir = e.ir;
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  const auto halfSize = FragmentUniform<Float2>(ir, HALF_SIZE_OVER_SIGMA);
  const auto color = FragmentUniform<Float4>(ir, COLOR);

  // Only the input alpha is consumed; the shadow color comes from the uniform.
  // TODO: Add dithering. The blurred coverage changes gradually from 1 to 0, which can quantize
  // into visible bands on an 8-bit target.

  const auto coverage = ShapeBlurRectCoverageOp::Emit(ir, e.perspCoord(0), halfSize);
  e.out(color * e.splat<Float4>(coverage) * e.inputOrWhite().aaaa());
}

void GLSLRectBlurFragmentProcessor::onSetData(UniformData*,
                                              UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(HALF_SIZE_OVER_SIGMA,
                               std::array<float, 2>{halfSizeOverSigma.x, halfSizeOverSigma.y});
  fragmentUniformData->setData(
      COLOR, std::array<float, 4>{color.red, color.green, color.blue, color.alpha});
}
}  // namespace tgfx
