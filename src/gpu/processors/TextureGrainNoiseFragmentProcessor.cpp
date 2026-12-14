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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/processors/TextureGrainNoiseFragmentProcessor.h"

namespace tgfx {

TextureGrainNoiseFragmentProcessor::TextureGrainNoiseFragmentProcessor(
    std::shared_ptr<TextureView> gradientView, const TextureGrainParams& params,
    const Matrix& coordMatrix)
    : FragmentProcessor(ClassID()), gradientView(std::move(gradientView)), params(params),
      coordTransform(coordMatrix) {
  addCoordTransform(&coordTransform);
}

void TextureGrainNoiseFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(coordTransform.matrix.hasPerspective() ? 1U : 0U);
}

size_t TextureGrainNoiseFragmentProcessor::onCountTextureSamplers() const {
  return gradientView == nullptr ? 0 : 1;
}

std::shared_ptr<Texture> TextureGrainNoiseFragmentProcessor::onTextureAt(size_t index) const {
  return index == 0 && gradientView != nullptr ? gradientView->getTexture() : nullptr;
}

SamplerState TextureGrainNoiseFragmentProcessor::onSamplerStateAt(size_t index) const {
  return index == 0 ? SamplerState(TileMode::Repeat, TileMode::Repeat, FilterMode::Nearest)
                    : SamplerState();
}

}  // namespace tgfx
