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
#include <cmath>
#include <limits>

namespace tgfx {

TextureGrainFragmentProcessor::TextureGrainFragmentProcessor(
    PlacementPtr<FragmentProcessor> displacedSource,
    PlacementPtr<FragmentProcessor> unshiftedSource,
    PlacementPtr<FragmentProcessor> attenuatedSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly)
    : FragmentProcessor(ClassID()), params(params), sourceAlphaOnly(sourceAlphaOnly) {
  registerChildProcessor(std::move(displacedSource));
  if (unshiftedSource != nullptr) {
    registerChildProcessor(std::move(unshiftedSource));
  }
  if (attenuatedSource != nullptr) {
    registerChildProcessor(std::move(attenuatedSource));
  }
  registerChildProcessor(std::move(noise));
}

bool TextureGrainFragmentProcessor::ComputeOffsetBasis(const Matrix& sourceToTexture,
                                                       const Matrix& surfaceToSource,
                                                       TextureGrainOffsetBasis* offsetBasis) {
  if (offsetBasis == nullptr) {
    return false;
  }
  // The basis is a direction-only transform. Large affine translations in tiled source images can
  // otherwise round through inverse composition before the unit displacement is recovered.
  auto sourceScaleX = surfaceToSource.getScaleX();
  auto sourceSkewY = surfaceToSource.getSkewY();
  auto sourceSkewX = surfaceToSource.getSkewX();
  auto sourceScaleY = surfaceToSource.getScaleY();
  auto determinant = sourceScaleX * sourceScaleY - sourceSkewX * sourceSkewY;
  if (!std::isfinite(determinant) || std::abs(determinant) <= std::numeric_limits<float>::min()) {
    return false;
  }
  auto invSource00 = sourceScaleY / determinant;
  auto invSource01 = -sourceSkewX / determinant;
  auto invSource10 = -sourceSkewY / determinant;
  auto invSource11 = sourceScaleX / determinant;
  auto textureScaleX = sourceToTexture.getScaleX();
  auto textureSkewY = sourceToTexture.getSkewY();
  auto textureSkewX = sourceToTexture.getSkewX();
  auto textureScaleY = sourceToTexture.getScaleY();
  offsetBasis->x = Point::Make(textureScaleX * invSource00 + textureSkewX * invSource10,
                               textureSkewY * invSource00 + textureScaleY * invSource10);
  offsetBasis->y = Point::Make(textureScaleX * invSource01 + textureSkewX * invSource11,
                               textureSkewY * invSource01 + textureScaleY * invSource11);
  return std::isfinite(offsetBasis->x.x) && std::isfinite(offsetBasis->x.y) &&
         std::isfinite(offsetBasis->y.x) && std::isfinite(offsetBasis->y.y);
}

void TextureGrainFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = 0;
  if (params.preserveInputAlpha) {
    flags |= 1;
  }
  if (sourceAlphaOnly) {
    flags |= 2;
  }
  bytesKey->write(flags);
}

}  // namespace tgfx
