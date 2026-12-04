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

#include "gpu/processors/TextureGrainFragmentProcessor.h"

namespace tgfx {

TextureGrainFragmentProcessor::TextureGrainFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, PlacementPtr<FragmentProcessor> originalSource,
    std::shared_ptr<TextureView> gradientView, const TextureGrainParams& params,
    bool sourceAlphaOnly, const Matrix& coordMatrix)
    : FragmentProcessor(ClassID()), gradientView(std::move(gradientView)), params(params),
      sourceAlphaOnly(sourceAlphaOnly), coordTransform(coordMatrix) {
  registerChildProcessor(std::move(source));
  if (originalSource != nullptr) {
    registerChildProcessor(std::move(originalSource));
  }
  addCoordTransform(&coordTransform);
}

void TextureGrainFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = 0;
  if (params.preserveInputAlpha) {
    flags |= 1;
  }
  if (sourceAlphaOnly) {
    flags |= 2;
  }
  if (coordTransform.matrix.hasPerspective()) {
    flags |= 4;
  }
  bytesKey->write(flags);
}

size_t TextureGrainFragmentProcessor::onCountTextureSamplers() const {
  return gradientView == nullptr ? 0 : 1;
}

std::shared_ptr<Texture> TextureGrainFragmentProcessor::onTextureAt(size_t index) const {
  return index == 0 && gradientView != nullptr ? gradientView->getTexture() : nullptr;
}

SamplerState TextureGrainFragmentProcessor::onSamplerStateAt(size_t index) const {
  return index == 0 ? SamplerState(TileMode::Repeat, TileMode::Repeat, FilterMode::Nearest)
                    : SamplerState();
}

}  // namespace tgfx
