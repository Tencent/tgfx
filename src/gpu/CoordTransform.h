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
struct CoordTransform {
  CoordTransform() = default;

  explicit CoordTransform(Matrix matrix, const TextureProxy* proxy = nullptr,
                          SrcRectConstraint constraint = SrcRectConstraint::Fast,
                          bool nearest = false)
      : matrix(matrix), textureProxy(proxy), constraint(constraint), nearest(nearest) {
  }

  Matrix getTotalMatrix() const;

  // Maps pixel coordinates to texture coordinates. Excludes the per-image transform.
  Matrix getPixelToTextureMatrix() const;

  // Distinguishes the shader variants that depend on the coordinate transform mode.
  uint32_t computeKey() const {
    uint32_t flags = constraint == SrcRectConstraint::Strict ? 1u : 0u;
    flags |= matrix.hasPerspective() ? 2u : 0u;
    flags |= constraint == SrcRectConstraint::Strict && nearest ? 4u : 0u;
    return flags;
  }

  Matrix matrix = {};
  const TextureProxy* textureProxy = nullptr;
  // Strict transforms map the per-quad source rect into their own texture coordinates.
  SrcRectConstraint constraint = SrcRectConstraint::Fast;
  // True if the transform's sampler uses nearest filtering on both min and mag filters.
  bool nearest = false;
};

// TextureCoordTransform is a non-polymorphic helper: processors own a concrete
// TextureCoordTransform, while base CoordTransform pointers only expose common transform fields.
class TextureCoordTransform : public CoordTransform {
 public:
  TextureCoordTransform(Matrix matrix, const TextureProxy* proxy, SrcRectConstraint constraint,
                        bool nearest, const Point& alphaStart,
                        const std::optional<Rect>& sampleArea);

  bool needsSubset() const;

  bool hasAlphaStart() const {
    return alphaStart != Point::Zero();
  }

  // Returns the RGBAAA alpha plane start in texture coordinates, or nullopt when there is no
  // separate alpha plane or the texture view is unavailable.
  std::optional<Point> getAlphaStart() const;

  // Returns the subset bounds in texture coordinates, or nullopt when no subset clamp is needed.
  std::optional<Rect> getSubset() const;

 private:
  // Pixel position in the source image where the RGBAAA alpha plane begins; zero means the
  // texture has no separate alpha plane.
  Point alphaStart = {};
  std::optional<Rect> sampleArea = std::nullopt;
};

// Maps a rect in pixel coordinates to texture coordinates, preserving the left, top, right, bottom
// order. BottomLeft origins are flipped and non-Rectangle textures are normalized unless
// keepPixelCoords is true.
Rect MapRectToTextureCoords(const TextureView* textureView, const Rect& rect, bool keepPixelCoords);

// Insets each side of a pixel-space subset rect, matching EmitStrictSubset/EmitInsetSubset in
// GLSLCoordTransform.cpp. Nearest filtering snaps outward to texel bounds before the inset, and
// any axis narrower than twice the inset collapses to its center.
Rect InsetSubsetRect(Rect rect, float inset, bool nearest);
}  // namespace tgfx
