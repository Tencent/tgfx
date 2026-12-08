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

#pragma once

#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"
#include "tgfx/core/Color.h"

namespace tgfx {

/**
 * Fills with a solid color modulated by the coverage of a rounded rectangle convolved with a
 * Gaussian kernel truncated at +/- 2 sigma. The cost does not depend on sigma.
 */
class RRectBlurFragmentProcessor : public FragmentProcessor {
 public:
  /**
   * Creates a processor that fills the given rounded rectangle with the given color and blurs it.
   * @param halfSizeOverSigma half the bounds size, each axis divided by its own sigma. Both
   * components must be positive.
   * @param cornerOverSigma the corner radius, each axis divided by its own sigma. Each component
   * must not exceed the matching halfSizeOverSigma component.
   * @param color the fill color, premultiplied.
   * @param coordMatrix maps the drawn coordinates into the space where the bounds are centered on
   * the origin and both axes are divided by sigma.
   */
  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator,
                                              const Point& halfSizeOverSigma,
                                              const Point& cornerOverSigma, PMColor color,
                                              const Matrix& coordMatrix);

  std::string name() const override {
    return "RRectBlurFragmentProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  friend class BlockAllocator;

  RRectBlurFragmentProcessor(const Point& halfSizeOverSigma, const Point& cornerOverSigma,
                             PMColor color, const Matrix& coordMatrix, int quadratureCount);

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  Point halfSizeOverSigma = {};
  Point cornerOverSigma = {};
  PMColor color = {};
  int quadratureCount = 0;
  CoordTransform coordTransform;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float2, HalfSizeOverSigma),
                      (Float2, CornerOverSigma),
                      (Float4, Color))
  // clang-format on
};
}  // namespace tgfx
