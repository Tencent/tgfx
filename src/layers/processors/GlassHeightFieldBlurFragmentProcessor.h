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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

enum class GlassHeightFieldBlurDirection { Horizontal, Vertical };

/**
 * Separable tent blur for the packed coverage height. RGB is filtered; alpha is preserved from the
 * center tap.
 */
class GlassHeightFieldBlurFragmentProcessor : public FragmentProcessor {
 public:
  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator,
                                              PlacementPtr<FragmentProcessor> source, float radius,
                                              GlassHeightFieldBlurDirection direction,
                                              int maxRadius);

  std::string name() const override {
    return "GlassHeightFieldBlurFragmentProcessor";
  }

  void emitCode(EmitArgs& args) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  GlassHeightFieldBlurFragmentProcessor(PlacementPtr<FragmentProcessor> source, float radius,
                                        GlassHeightFieldBlurDirection direction, int maxRadius);

  void onComputeProcessorKey(BytesKey* key) const override;

  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  float radius = 0.0f;
  GlassHeightFieldBlurDirection direction = GlassHeightFieldBlurDirection::Horizontal;
  int maxRadius = 16;

  friend class BlockAllocator;
};

}  // namespace tgfx
