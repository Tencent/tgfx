/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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
#include "gpu/processors/Blur1DFragmentProcessor.h"

namespace tgfx {

enum class GaussianBlurDirection { Horizontal, Vertical };

class GaussianBlur1DFragmentProcessor : public Blur1DFragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;
  /**
   * Creates a gaussian blur processor that samples the child along the given direction with the
   * specified step. sigma is the standard deviation of the gaussian kernel in pixels. Returns
   * nullptr when the processor or maxSigma is invalid, otherwise returns the child processor
   * unchanged when sigma is not finite or not positive, or when stepLength is not positive.
   */
  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator,
                                              PlacementPtr<FragmentProcessor> processor,
                                              float sigma, GaussianBlurDirection direction,
                                              float stepLength, int maxSigma);

  std::string name() const override {
    return "GaussianBlur1DFragmentProcessor";
  }

  int getMaxSigma() const {
    return maxSigma;
  }

  /**
   * Writes the normalized half-kernel of a gaussian with the given sigma into weights and returns
   * its radius, ceil(2 * sigma) clamped to maxRadius. weights must hold maxRadius + 1 entries:
   * weights[0] is the center weight and weights[i] the shared weight of offsets +i and -i. A sigma
   * of zero yields a single center weight of 1.
   */
  static int ComputeHalfKernel(float sigma, float* weights, int maxRadius);

  GaussianBlurDirection getDirection() const {
    return direction;
  }

  float getStepLength() const {
    return stepLength;
  }

 protected:
  GaussianBlur1DFragmentProcessor(PlacementPtr<FragmentProcessor> processor, float sigma,
                                  GaussianBlurDirection direction, float stepLength, int maxSigma);

  /// The kernel slot count the tap range can reach. It is what the emitted kernel weight guards
  /// and what the program key carries, so two maxSigma values that reach the same slot count share
  /// one program.
  int kernelSlotCount() const;

  // The direction in which the blur is applied.
  GaussianBlurDirection direction = GaussianBlurDirection::Horizontal;
  // The pixel offset between adjacent samples.
  float stepLength = 1.f;
  // The maximum allowed sigma, bounding the shader loop and the kernel table size.
  int maxSigma = 10;

  void computeKernel(float strength) override;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float2, tapStep),
                      (Int1, tapRadius),
                      (Float4, kernelSlot, Blur1DFragmentProcessor::KERNEL_VEC4_COUNT))
  // clang-format on
};
}  // namespace tgfx
