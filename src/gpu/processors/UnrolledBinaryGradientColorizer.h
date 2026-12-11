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
#include "gpu/processors/FragmentProcessor.h"
#include "tgfx/core/Color.h"

namespace tgfx {
class UnrolledBinaryGradientColorizer : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;
  static constexpr int MaxColorCount = 16;
  /// The per-interval slot count: eight vec4 slots each pack two intervals' scales (or biases).
  static constexpr int kSlotCount = 8;

  static PlacementPtr<UnrolledBinaryGradientColorizer> Make(BlockAllocator* allocator,
                                                            const Color* colors,
                                                            const float* positions, int count);

  std::string name() const override {
    return "UnrolledBinaryGradientColorizer";
  }

  int getIntervalCount() const {
    return intervalCount;
  }

  // Copies the piecewise-linear segments as scale/bias pairs plus the search thresholds.
  void getSegments(Color* outScales, Color* outBiases, Rect* outThresholds1_7,
                   Rect* outThresholds9_13) const {
    for (int i = 0; i < kSlotCount; ++i) {
      outScales[i] = scales[i];
      outBiases[i] = biases[i];
    }
    *outThresholds1_7 = thresholds1_7;
    *outThresholds9_13 = thresholds9_13;
  }

 protected:
  UnrolledBinaryGradientColorizer(int intervalCount, Color* inScales, Color* inBiases,
                                  Rect thresholds1_7, Rect thresholds9_13)
      : FragmentProcessor(ClassID()), intervalCount(intervalCount), thresholds1_7(thresholds1_7),
        thresholds9_13(thresholds9_13) {
    // The slots live in arrays: declaration, upload and segment export all index one layout.
    for (int i = 0; i < kSlotCount; ++i) {
      scales[i] = inScales[i];
      biases[i] = inBiases[i];
    }
  }

  int intervalCount;
  Color scales[kSlotCount];
  Color biases[kSlotCount];
  Rect thresholds1_7;
  Rect thresholds9_13;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, thresholds1_7),
                      (Float4, thresholds9_13),
                      (Float4, scaleSlots, UnrolledBinaryGradientColorizer::kSlotCount),
                      (Float4, biasSlots, UnrolledBinaryGradientColorizer::kSlotCount))
  // clang-format on
};
}  // namespace tgfx
