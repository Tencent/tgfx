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

#include "layers/processors/RRectBlurFragmentProcessor.h"
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/emit/UniformStruct.h"
#include "layers/processors/ShapeBlurFunctions.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float2, HalfSizeOverSigma), (Float2, CornerOverSigma),
                    (Float4, Color))

}  // namespace

RRectBlurFragmentProcessor::RRectBlurFragmentProcessor(const Point& halfSizeOverSigma,
                                                       const Point& cornerOverSigma, PMColor color,
                                                       const Matrix& coordMatrix,
                                                       int quadratureCount)
    : FragmentProcessor(ClassID()), halfSizeOverSigma(halfSizeOverSigma),
      cornerOverSigma(cornerOverSigma), color(color), quadratureCount(quadratureCount),
      coordTransform(coordMatrix) {
  addCoordTransform(&coordTransform);
}

void RRectBlurFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  // Geometry and color are uniforms, so they do not affect the program. The quadrature count is
  // baked into the shader source, so instances differing in it need separate programs.
  bytesKey->write(static_cast<uint32_t>(quadratureCount));
}

PlacementPtr<FragmentProcessor> RRectBlurFragmentProcessor::Make(BlockAllocator* allocator,
                                                                 const Point& halfSizeOverSigma,
                                                                 const Point& cornerOverSigma,
                                                                 PMColor color,
                                                                 const Matrix& coordMatrix) {
  DEBUG_ASSERT(halfSizeOverSigma.x > 0.0f && halfSizeOverSigma.y > 0.0f &&
               cornerOverSigma.x <= halfSizeOverSigma.x &&
               cornerOverSigma.y <= halfSizeOverSigma.y);
  return allocator->make<RRectBlurFragmentProcessor>(halfSizeOverSigma, cornerOverSigma, color,
                                                     coordMatrix,
                                                     GetRRectBlurQuadratureCount(cornerOverSigma));
}

void RRectBlurFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  // The effect's own per-draw constants register here, in the block order the hand-written
  // registration used.
  auto p = FParameters::declare(ir);
  const auto& halfSize = p.HalfSizeOverSigma;
  const auto& corner = p.CornerOverSigma;
  const auto& color = p.Color;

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

void RRectBlurFragmentProcessor::onSetData(UniformData*, UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.HalfSizeOverSigma = {halfSizeOverSigma.x, halfSizeOverSigma.y};
  p.CornerOverSigma = {cornerOverSigma.x, cornerOverSigma.y};
  p.Color = {color.red, color.green, color.blue, color.alpha};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
