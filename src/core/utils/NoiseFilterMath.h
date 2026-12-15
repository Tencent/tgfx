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

#pragma once

#include <array>

namespace tgfx {

// Matrices shared by the legacy NoiseFilter/NoiseStyle shader graph and the fused noise overlay
// fragment processor. Keeping them in one place guarantees both paths apply identical math.
inline constexpr std::array<float, 20> NoiseLumaMatrix() {
  return {
      0.0f,    0.0f,    0.0f,    0.0f, 0.0f,
      0.0f,    0.0f,    0.0f,    0.0f, 0.0f,
      0.0f,    0.0f,    0.0f,    0.0f, 0.0f,
      0.2126f, 0.7152f, 0.0722f, 0.0f, 0.0f,
  };
}

inline constexpr std::array<float, 20> NoiseContrastMatrix() {
  return {
      2.0f,  0.0f, 0.0f, 0.0f, -0.5f,
      0.0f,  2.0f, 0.0f, 0.0f, -0.5f,
      0.0f,  0.0f, 2.0f, 0.0f, -0.5f,
      0.0f,  0.0f, 0.0f, 1.0f, 0.0f,
  };
}

inline std::array<float, 20> NoiseAlphaScaleMatrix(float opacity) {
  return {
      1.0f, 0.0f, 0.0f, 0.0f,    0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,    0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,    0.0f,
      0.0f, 0.0f, 0.0f, opacity, 0.0f,
  };
}

}  // namespace tgfx
