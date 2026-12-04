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

#pragma once

#include <cstdint>

namespace tgfx {

constexpr int TextureGrainOctaveCount = 3;
// FractalNoise clamps each output channel to [0, 1], making the signed displacement [-1, 1].
constexpr float TextureGrainDisplacementScale = 1.0f;

constexpr float TextureGrainMaximumOctaveScale() {
  float scale = 1.0f;
  for (int octave = 1; octave < TextureGrainOctaveCount; ++octave) {
    scale *= 2.0f;
  }
  return scale;
}

// Maps the public uint32 seed to [1, 0xFFFFFF] so Shader's float seed preserves every value
// exactly and SVG receives a non-zero seed in the same range.
uint32_t TextureGrainSeed(uint32_t seed);

}  // namespace tgfx
