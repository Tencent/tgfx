/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "tgfx/core/ColorFilter.h"

namespace tgfx {
class AlphaThresholdColorFilter : public ColorFilter {
 public:
  explicit AlphaThresholdColorFilter(float threshold) : threshold(threshold){};

  bool affectsTransparentBlack() const override {
    // GLSL step(threshold, 0) returns 1 when threshold <= 0, making transparent pixels opaque.
    return threshold <= 0.0f;
  }

  float threshold = 0.0f;

 protected:
  Type type() const override {
    return Type::AlphaThreshold;
  }

  bool isEqual(const ColorFilter* colorFilter) const override;

  bool writeKey(BytesKey* key) const override;

 private:
  PlacementPtr<FragmentProcessor> asFragmentProcessor(
      Context* context, const std::shared_ptr<ColorSpace>& dstColorSpace) const override;
};
}  // namespace tgfx
