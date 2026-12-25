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

#pragma once

#include <algorithm>
#include <cmath>
#include "core/utils/MathExtra.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

/**
 * Maximum distance, in device pixels, that a clip bound may differ from an integer pixel position
 * and still be counted as that pixel. It absorbs the floating-point rounding error from computing
 * analytic clip bounds, and is used both when rounding a bound to the pixel grid and when checking
 * whether a bound is pixel-aligned.
 *
 * The value 1e-3 is tied to coverage: a clip edge's coverage changes with its distance to the
 * pixel, so limiting the distance also limits the coverage error. As long as coverage stays within
 * 0.5 * 1/256 of its intended value, it shouldn't affect the final pixel values.
 */
static constexpr float CLIP_BOUNDS_TOLERANCE = 1e-3f;

inline bool IsClipPixelAligned(float value) {
  return fabsf(roundf(value) - value) <= CLIP_BOUNDS_TOLERANCE;
}

inline bool IsClipPixelAligned(const Rect& rect) {
  return IsClipPixelAligned(rect.left) && IsClipPixelAligned(rect.top) &&
         IsClipPixelAligned(rect.right) && IsClipPixelAligned(rect.bottom);
}

// Shape draws cap the sampling scale before applying a shader's local matrix.
inline float GetShapeDrawScale(const Matrix& matrix) {
  return std::min(matrix.getMaxScale(), 1.0f);
}

inline Rect ToLocalBounds(const Rect& bounds, const Matrix& viewMatrix) {
  Matrix invertMatrix = {};
  if (!viewMatrix.invert(&invertMatrix)) {
    return {};
  }
  auto localBounds = bounds;
  invertMatrix.mapRect(&localBounds);
  return localBounds;
}

// Returns the translation-free Jacobian at the bounds center. Perspective affine coefficients vary
// with destination translation, while this local derivative does not, so tiles derive one density.
inline bool TryGetLocalJacobianAtCenter(const Matrix& matrix, const Rect& bounds,
                                        Matrix* localMatrix) {
  if (localMatrix == nullptr) {
    return false;
  }
  if (!matrix.hasPerspective()) {
    *localMatrix = matrix;
  } else {
    const double x = bounds.centerX();
    const double y = bounds.centerY();
    const double p = matrix.get(6);
    const double q = matrix.get(7);
    const double w = p * x + q * y + matrix.get(8);
    if (!std::isfinite(w) || FloatNearlyZero(static_cast<float>(w))) {
      return false;
    }
    const double nx = matrix.get(0) * x + matrix.get(1) * y + matrix.get(2);
    const double ny = matrix.get(3) * x + matrix.get(4) * y + matrix.get(5);
    *localMatrix =
        Matrix::MakeAll(static_cast<float>((matrix.get(0) * w - nx * p) / (w * w)),
                        static_cast<float>((matrix.get(1) * w - nx * q) / (w * w)), 0.0f,
                        static_cast<float>((matrix.get(3) * w - ny * p) / (w * w)),
                        static_cast<float>((matrix.get(4) * w - ny * q) / (w * w)), 0.0f);
  }
  localMatrix->setTranslateX(0.0f);
  localMatrix->setTranslateY(0.0f);
  const auto maxScale = localMatrix->getMaxScale();
  return std::isfinite(maxScale) && !FloatNearlyZero(maxScale);
}

}  // namespace tgfx
