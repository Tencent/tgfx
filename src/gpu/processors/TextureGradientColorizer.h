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

#include <utility>
#include "gpu/ResourceAllocator.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {
class TextureGradientColorizer : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  static PlacementPtr<TextureGradientColorizer> Make(BlockAllocator* allocator,
                                                     std::shared_ptr<TextureProxy> gradient);

  std::string name() const override {
    return "TextureGradientColorizer";
  }

 protected:
  explicit TextureGradientColorizer(std::shared_ptr<TextureProxy> gradient)
      : FragmentProcessor(ClassID()), gradient(std::move(gradient)) {
    setEstimatedTextureSamplerCount(this->gradient != nullptr ? 1 : 0);
  }

  size_t onCountTextureSamplers() const override {
    return gradient->getTextureView() ? 1 : 0;
  }

  std::shared_ptr<Texture> onTextureAt(size_t) const override {
    auto textureView = gradient->getTextureView();
    return textureView ? textureView->getTexture() : nullptr;
  }

  void onPrepareResources(ResourceAllocator* resources) override {
    resources->acquire(gradient);
  }

  std::shared_ptr<TextureProxy> gradient = nullptr;

 public:
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
};
}  // namespace tgfx
