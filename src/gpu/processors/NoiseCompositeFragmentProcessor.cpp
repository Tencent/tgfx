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

#include "gpu/processors/NoiseCompositeFragmentProcessor.h"

namespace tgfx {

NoiseCompositeFragmentProcessor::NoiseCompositeFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, PlacementPtr<FragmentProcessor> noise,
    BlendMode blendMode)
    : FragmentProcessor(ClassID()), blendMode(blendMode) {
  registerChildProcessor(std::move(source));
  registerChildProcessor(std::move(noise));
}

void NoiseCompositeFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(blendMode));
}

}  // namespace tgfx
