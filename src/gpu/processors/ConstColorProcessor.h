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
enum class InputMode { Ignore = 0, ModulateRGBA = 1, ModulateA = 2 };

class ConstColorProcessor : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  static PlacementPtr<ConstColorProcessor> Make(BlockAllocator* allocator, PMColor color,
                                                InputMode inputMode);

  std::string name() const override {
    return "ConstColorProcessor";
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  ConstColorProcessor(PMColor color, InputMode mode)
      : FragmentProcessor(ClassID()), color(color), inputMode(mode) {
  }

  PMColor color;
  InputMode inputMode;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, constColor))
  // clang-format on
};
}  // namespace tgfx
