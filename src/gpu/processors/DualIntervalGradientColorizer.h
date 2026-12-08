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
class DualIntervalGradientColorizer : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  static PlacementPtr<DualIntervalGradientColorizer> Make(BlockAllocator* allocator, Color c0,
                                                          Color c1, Color c2, Color c3,
                                                          float threshold);

  std::string name() const override {
    return "DualIntervalGradientColorizer";
  }

  const Color& getScale01() const {
    return scale01;
  }

  const Color& getBias01() const {
    return bias01;
  }

  const Color& getScale23() const {
    return scale23;
  }

  const Color& getBias23() const {
    return bias23;
  }

  float getThreshold() const {
    return threshold;
  }

 protected:
  DualIntervalGradientColorizer(Color scale01, Color bias01, Color scale23, Color bias23,
                                float threshold)
      : FragmentProcessor(ClassID()), scale01(scale01), bias01(bias01), scale23(scale23),
        bias23(bias23), threshold(threshold) {
  }

  Color scale01;
  Color bias01;
  Color scale23;
  Color bias23;
  float threshold;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, scale01),
                      (Float4, bias01),
                      (Float4, scale23),
                      (Float4, bias23),
                      (Float1, threshold))
  // clang-format on
};
}  // namespace tgfx
