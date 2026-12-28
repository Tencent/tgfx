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

#include <optional>
#include "gpu/proxies/TextureProxy.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/SrcRectConstraint.h"

namespace tgfx {
class SamplerState;
class UniformData;

struct CoordTransform {
  CoordTransform() = default;

  explicit CoordTransform(Matrix matrix, const TextureProxy* proxy = nullptr,
                          SrcRectConstraint constraint = SrcRectConstraint::Fast,
                          bool nearest = false)
      : matrix(matrix), textureProxy(proxy), constraint(constraint), nearest(nearest) {
  }

  Matrix getTotalMatrix() const;

  Matrix getPixelToTextureMatrix() const;

  Matrix matrix = {};
  const TextureProxy* textureProxy = nullptr;
  // Strict transforms map the per-quad source rect into their own texture coordinates.
  SrcRectConstraint constraint = SrcRectConstraint::Fast;
  // True if the transform's sampler uses nearest filtering on both min and mag filters.
  bool nearest = false;
};

class TextureCoordTransform : public CoordTransform {
 public:
  TextureCoordTransform(Matrix matrix, const TextureProxy* proxy, SrcRectConstraint constraint,
                        bool nearest, const Point& alphaStart,
                        const std::optional<Rect>& sampleArea);

  static Rect InsetSubsetRect(Rect rect, float inset);

  bool needsSubset() const;

  bool hasAlphaStart() const {
    return alphaStart != Point::Zero();
  }

  void setUniformData(UniformData* fragmentUniformData, const SamplerState& samplerState) const;

 private:
  Point alphaStart = {};
  std::optional<Rect> sampleArea = std::nullopt;
};
}  // namespace tgfx
