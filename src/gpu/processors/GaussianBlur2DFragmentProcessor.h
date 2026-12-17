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

#include <array>
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

/**
 * Blurs its child with a gaussian in a single pass by sampling the full (2 * radiusX + 1) x
 * (2 * radiusY + 1) neighbourhood. The weights are the product of the two half-kernels the
 * separable blur would use, so the result matches the two-pass blur up to the rounding of its
 * intermediate target. It only pays off for small kernels, where the extra samples cost less than
 * the render pass they save.
 */
class GaussianBlur2DFragmentProcessor : public FragmentProcessor {
 public:
  // The largest sigma the single pass supports. Its kernel radius ceil(2 * sigma) bounds the
  // shader loops, so a pixel takes at most (2 * MAX_RADIUS + 1)^2 samples.
  static constexpr float MAX_SIGMA = 2.0f;
  static constexpr int MAX_RADIUS = 4;
  static constexpr int KERNEL_SIZE = MAX_RADIUS + 1;
  static constexpr int KERNEL_VEC4_COUNT = (KERNEL_SIZE + 3) / 4;
  // kernel_weight_2.inc takes exactly two vec4 slots and has no slot count to guard a third, so
  // the table and the loop bound must agree with that body.
  static_assert(KERNEL_VEC4_COUNT == 2,
                "kernel_weight_2.inc reads two vec4 slots; update the operator with the table");
  static_assert(MAX_RADIUS + 1 <= 4 * KERNEL_VEC4_COUNT,
                "the blur loop can address only the lanes the kernel slots carry");

  /**
   * Creates the processor. Pixel (x, y) of the target reads the child around (x, y) + origin,
   * where origin is measured in target pixels. Both sigmas must lie in [0, MAX_SIGMA] and at least
   * one must be positive; returns nullptr otherwise or when the child is null.
   */
  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator,
                                              PlacementPtr<FragmentProcessor> processor,
                                              float sigmaX, float sigmaY, const Point& origin);

  std::string name() const override {
    return "GaussianBlur2DFragmentProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  friend class BlockAllocator;

  GaussianBlur2DFragmentProcessor(PlacementPtr<FragmentProcessor> processor, float sigmaX,
                                  float sigmaY, const Point& origin);

  Point origin = {};
  int radiusX = 0;
  int radiusY = 0;
  // Normalized half-kernels, see GaussianBlur1DFragmentProcessor::ComputeHalfKernel().
  std::array<float, KERNEL_SIZE> kernelX = {};
  std::array<float, KERNEL_SIZE> kernelY = {};

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, KernelX, 2),
                      (Float4, KernelY, 2),
                      (Int1, RadiusX),
                      (Int1, RadiusY),
                      (Float2, StepX),
                      (Float2, StepY),
                      (Float2, Origin))
  // clang-format on
};
}  // namespace tgfx
