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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "core/filters/TextureImageFilter.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

class TextureGrainFragmentProcessor : public FragmentProcessor {
 public:
  static PlacementPtr<TextureGrainFragmentProcessor> Make(
      BlockAllocator* allocator, PlacementPtr<FragmentProcessor> source,
      PlacementPtr<FragmentProcessor> originalSource, PlacementPtr<FragmentProcessor> noise,
      const TextureGrainParams& params, bool sourceAlphaOnly);

  std::string name() const override {
    return "TextureGrainFragmentProcessor";
  }

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  void emitCode(EmitArgs& args) const override;
  friend class BlockAllocator;

  TextureGrainFragmentProcessor(PlacementPtr<FragmentProcessor> source,
                                PlacementPtr<FragmentProcessor> originalSource,
                                PlacementPtr<FragmentProcessor> noise,
                                const TextureGrainParams& params, bool sourceAlphaOnly);

  TextureGrainParams params = {};
  bool sourceAlphaOnly = false;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;
};

}  // namespace tgfx
