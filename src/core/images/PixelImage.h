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

#include "tgfx/core/Image.h"

namespace tgfx {
PlacementPtr<FragmentProcessor> MakeTextureFragmentProcessor(
    const FPArgs& args, std::shared_ptr<TextureProxy> textureProxy,
    const SamplingArgs& samplingArgs, const Matrix* uvMatrix, bool isYUV, bool forceAsMask);

/**
 * The base class for all images that are directly backed by a block of pixels and can lock a
 * texture proxy.
 */
class PixelImage : public Image {
 public:
  virtual bool isYUV() const {
    return false;
  }

 protected:
  bool hasMipmaps() const final {
    return mipmapped;
  }

  explicit PixelImage(bool mipmapped) : mipmapped(mipmapped) {
  }

  PlacementPtr<FragmentProcessor> asFragmentProcessor(const FPArgs& args,
                                                      const SamplingArgs& samplingArgs,
                                                      const Matrix* uvMatrix) const override;

  bool mipmapped = false;
};
}  // namespace tgfx
