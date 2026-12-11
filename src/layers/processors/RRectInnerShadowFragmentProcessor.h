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
 * Fills with the inner shadow of a rounded rectangle in the given color.
 *
 * An inner shadow here is formed by two rounded rectangles, a shadow shape and a mask: the
 * blurred coverage of the mask is complemented and then clipped to the shadow shape.
 *
 * The shadow shape and the blur are measured in separate spaces: the shadow shape stays in
 * content pixels so its antialiased edge is one pixel wide whatever the blur is, while the mask
 * lives in its own sigma-normalized space, which may be displaced from the shadow shape.
 */
class RRectInnerShadowFragmentProcessor : public FragmentProcessor {
 public:
  /**
   * Creates a processor that draws the inner shadow left inside the shadow rounded rectangle by the
   * inset mask rounded rectangle's blurred coverage, in the given color.
   * @param shadowHalfSize half the shadow bounds size, in content pixels. Both components must be
   * positive.
   * @param shadowCornerRadius the shadow corner radius per axis, in content pixels. The two
   * components may differ, describing an elliptical corner. Each component must not exceed the
   * matching shadowHalfSize component.
   * @param maskHalfOverSigma half the mask bounds size, each axis divided by its own sigma. Both
   * components must be positive.
   * @param maskCornerOverSigma the mask corner radius, each axis divided by its own sigma. Each
   * component must not exceed the matching maskHalfOverSigma component.
   * @param color the fill color, premultiplied.
   * @param shadowCoordMatrix maps the drawn coordinates into content pixels centered on the shadow
   * shape.
   * @param maskCoordMatrix maps the drawn coordinates into the space where the mask bounds are
   * centered on the origin and both axes are divided by sigma.
   */
  static PlacementPtr<FragmentProcessor> Make(
      BlockAllocator* allocator, const Point& shadowHalfSize, const Point& shadowCornerRadius,
      const Point& maskHalfOverSigma, const Point& maskCornerOverSigma, PMColor color,
      const Matrix& shadowCoordMatrix, const Matrix& maskCoordMatrix);

  std::string name() const override {
    return "RRectInnerShadowFragmentProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  friend class BlockAllocator;

  RRectInnerShadowFragmentProcessor(const Point& shadowHalfSize, const Point& shadowCornerRadius,
                                    const Point& maskHalfOverSigma,
                                    const Point& maskCornerOverSigma, PMColor color,
                                    const Matrix& shadowCoordMatrix, const Matrix& maskCoordMatrix,
                                    int quadratureCount);

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  Point shadowHalfSize = {};
  Point shadowCornerRadius = {};
  Point maskHalfOverSigma = {};
  Point maskCornerOverSigma = {};
  PMColor color = {};
  int quadratureCount = 0;
  CoordTransform shadowCoordTransform;
  CoordTransform maskCoordTransform;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float2, MaskHalfOverSigma),
                      (Float2, MaskCornerOverSigma),
                      (Float2, ShadowHalfSize),
                      (Float2, ShadowCornerRadius),
                      (Float4, Color))
  // clang-format on
};
}  // namespace tgfx
