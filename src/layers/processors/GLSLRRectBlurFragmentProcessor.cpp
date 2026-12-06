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

#include "GLSLRRectBlurFragmentProcessor.h"
#include "GLSLShapeBlurFunctions.h"
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {
namespace {
constexpr char HALF_SIZE_OVER_SIGMA[] = "HalfSizeOverSigma";
constexpr char CORNER_OVER_SIGMA[] = "CornerOverSigma";
}  // namespace

PlacementPtr<FragmentProcessor> RRectBlurFragmentProcessor::Make(BlockAllocator* allocator,
                                                                 const Point& halfSizeOverSigma,
                                                                 const Point& cornerOverSigma,
                                                                 PMColor color,
                                                                 const Matrix& coordMatrix) {
  DEBUG_ASSERT(halfSizeOverSigma.x > 0.0f && halfSizeOverSigma.y > 0.0f &&
               cornerOverSigma.x <= halfSizeOverSigma.x &&
               cornerOverSigma.y <= halfSizeOverSigma.y);
  return allocator->make<GLSLRRectBlurFragmentProcessor>(
      halfSizeOverSigma, cornerOverSigma, color, coordMatrix,
      GetRRectBlurQuadratureCount(cornerOverSigma));
}

GLSLRRectBlurFragmentProcessor::GLSLRRectBlurFragmentProcessor(const Point& halfSizeOverSigma,
                                                               const Point& cornerOverSigma,
                                                               PMColor color,
                                                               const Matrix& coordMatrix,
                                                               int quadratureCount)
    : RRectBlurFragmentProcessor(halfSizeOverSigma, cornerOverSigma, color, coordMatrix,
                                 quadratureCount) {
}

void GLSLRRectBlurFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  const auto halfSize = FragmentUniform<Float2>(ir, HALF_SIZE_OVER_SIGMA);
  const auto corner = FragmentUniform<Float2>(ir, CORNER_OVER_SIGMA);
  const auto color = FragmentUniform<Float4>(ir, COLOR);

  // Only the input alpha is consumed; the shadow color comes from the uniform.
  // TODO: Add dithering. The blurred coverage changes gradually from 1 to 0, which can quantize
  // into visible bands on an 8-bit target.

  const auto coord = e.perspCoord(0);
  const bool highQuadrature = quadratureCount >= 8;
  const auto coverage = highQuadrature
                            ? ShapeBlurRRectCoverageHighOp::Emit(ir, coord, halfSize, corner)
                            : ShapeBlurRRectCoverageLowOp::Emit(ir, coord, halfSize, corner);
  e.out(color * e.splat<Float4>(coverage) * e.inputOrWhite().aaaa());
}

void GLSLRRectBlurFragmentProcessor::onSetData(UniformData*,
                                               UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(HALF_SIZE_OVER_SIGMA,
                               std::array<float, 2>{halfSizeOverSigma.x, halfSizeOverSigma.y});
  fragmentUniformData->setData(CORNER_OVER_SIGMA,
                               std::array<float, 2>{cornerOverSigma.x, cornerOverSigma.y});
  fragmentUniformData->setData(
      COLOR, std::array<float, 4>{color.red, color.green, color.blue, color.alpha});
}
}  // namespace tgfx
