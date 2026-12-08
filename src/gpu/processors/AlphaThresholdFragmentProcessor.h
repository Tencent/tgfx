/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

namespace tgfx {
class AlphaThresholdFragmentProcessor : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  static PlacementPtr<AlphaThresholdFragmentProcessor> Make(BlockAllocator* allocator,
                                                            float threshold);

  std::string name() const override {
    return "AlphaThresholdFragmentProcessor";
  }

  /** The alpha cutoff the processor was built with. */
  float getThreshold() const {
    return threshold;
  }

 protected:
  explicit AlphaThresholdFragmentProcessor(float threshold)
      : FragmentProcessor(ClassID()), threshold(threshold) {
  }

  float threshold = 0.0f;

 public:
  Value<Float4> emitCode(ShaderCtx& ctx) const override;

  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

 private:
  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float1, threshold))
  // clang-format on
};
}  // namespace tgfx
