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
  Matrix inverseSurfaceToSource = Matrix::I();
  if (!surfaceToSource.invert(&inverseSurfaceToSource)) {
    return false;
  }
  auto sourceFromTexture = sourceToTexture;
  sourceFromTexture.preConcat(inverseSurfaceToSource);
  Point points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
  sourceFromTexture.mapPoints(points, 3);
  offsetBasis->x = Point::Make(points[1].x - points[0].x, points[1].y - points[0].y);
  offsetBasis->y = Point::Make(points[2].x - points[0].x, points[2].y - points[0].y);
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
