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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/processors/OverlayCompositeFragmentProcessor.h"

namespace tgfx {

namespace {
constexpr uint32_t FusedCoordinateFlag = 1u << 8;
}

OverlayCompositeFragmentProcessor::OverlayCompositeFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, PlacementPtr<FragmentProcessor> overlay,
    BlendMode blendMode, const CoordTransform* outerTransform)
    : FragmentProcessor(ClassID()), blendMode(blendMode) {
  if (outerTransform != nullptr) {
    this->outerTransform = *outerTransform;
    addCoordTransform(&this->outerTransform);
  }
  registerChildProcessor(std::move(source));
  registerChildProcessor(std::move(overlay));
}

void OverlayCompositeFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  auto flags = static_cast<uint32_t>(blendMode);
  if (numCoordTransforms() > 0) {
    flags |= FusedCoordinateFlag;
  }
  bytesKey->write(flags);
}

}  // namespace tgfx
