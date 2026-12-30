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
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

namespace tgfx::vector {

/**
 * Six-value affine transform shared by the vector module. Mapping is:
 * x' = scaleX * x + skewX * y + translateX; y' = skewY * x + scaleY * y + translateY.
 * The default value is the identity transform. The field layout matches evaluation::TextPathMatrix
 * and tgfx::Matrix's affine part so hosts can copy fields directly.
 */
struct Matrix {
  float scaleX = 1.0f;
  float skewX = 0.0f;
  float translateX = 0.0f;
  float skewY = 0.0f;
  float scaleY = 1.0f;
  float translateY = 0.0f;
};

/**
 * Composes two affine transforms in the TGFX matrix order: returns outer * inner, which applies
 * inner first and then outer. Each component expression order matches TGFX Matrix::setConcat so
 * nested group and repeater composition keeps the host-visible float rounding.
 * @param outer transform applied last (left-hand matrix).
 * @param inner transform applied first (right-hand matrix).
 * @return composed affine transform outer * inner.
 */
inline Matrix ComposeMatrix(const Matrix& outer, const Matrix& inner) {
  Matrix result = {};
  result.scaleX = inner.scaleX * outer.scaleX + inner.skewY * outer.skewX;
  result.skewX = inner.skewX * outer.scaleX + inner.scaleY * outer.skewX;
  result.translateX =
      (inner.translateX * outer.scaleX + outer.translateX) + inner.translateY * outer.skewX;
  result.skewY = inner.scaleX * outer.skewY + inner.skewY * outer.scaleY;
  result.scaleY = inner.scaleY * outer.scaleY + inner.skewX * outer.skewY;
  result.translateY =
      (inner.translateY * outer.scaleY + outer.translateY) + inner.translateX * outer.skewY;
  return result;
}

}  // namespace tgfx::vector
