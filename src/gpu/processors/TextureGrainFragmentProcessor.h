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

// Maps one source-image pixel step to the displaced child's texture coordinate space.
struct TextureGrainOffsetBasis {
  Point x = Point::Zero();
  Point y = Point::Zero();
};

class TextureGrainFragmentProcessor : public FragmentProcessor {
 public:
  static PlacementPtr<TextureGrainFragmentProcessor> Make(
      BlockAllocator* allocator, PlacementPtr<FragmentProcessor> displacedSource,
      PlacementPtr<FragmentProcessor> unshiftedSource,
      PlacementPtr<FragmentProcessor> attenuatedSource, PlacementPtr<FragmentProcessor> noise,
      const TextureGrainParams& params, bool sourceAlphaOnly);

  static bool ComputeOffsetBasis(const Matrix& sourceToTexture, const Matrix& surfaceToSource,
                                 TextureGrainOffsetBasis* offsetBasis);

  std::string name() const override {
    return "TextureGrainFragmentProcessor";
  }

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  TextureGrainFragmentProcessor(PlacementPtr<FragmentProcessor> displacedSource,
                                PlacementPtr<FragmentProcessor> unshiftedSource,
                                PlacementPtr<FragmentProcessor> attenuatedSource,
                                PlacementPtr<FragmentProcessor> noise,
                                const TextureGrainParams& params, bool sourceAlphaOnly);

  TextureGrainParams params = {};
  bool sourceAlphaOnly = false;

  friend class GLSLTextureGrainFragmentProcessor;
};

}  // namespace tgfx
