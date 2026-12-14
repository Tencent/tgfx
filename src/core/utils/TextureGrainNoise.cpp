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

#include "core/utils/TextureGrainNoise.h"
#include <algorithm>
#include <cmath>

namespace tgfx {

namespace {

constexpr float TwoPi = 6.28318530717958647692f;

uint32_t MixBits(uint32_t value) {
  value ^= value >> 16;
  value *= 0x7feb352dU;
  value ^= value >> 15;
  value *= 0x846ca68bU;
  value ^= value >> 16;
  return value;
}

uint32_t CellHash(int x, int y, int channel) {
  auto ux = static_cast<uint32_t>(x);
  auto uy = static_cast<uint32_t>(y);
  auto salt = static_cast<uint32_t>(channel) * 0x9e3779b9U;
  return MixBits(ux + MixBits(uy + salt));
}

uint8_t EncodeSigned(float value) {
  value = std::clamp(value, -1.0f, 1.0f);
  return static_cast<uint8_t>(std::lround((value * 0.5f + 0.5f) * 255.0f));
}

}  // namespace

static std::vector<uint8_t> BuildTextureGrainGradientTable() {
  constexpr int tableSize = TextureGrainTableSize;
  std::vector<uint8_t> table(static_cast<size_t>(tableSize) * static_cast<size_t>(tableSize) * 4);
  for (int y = 0; y < tableSize; ++y) {
    for (int x = 0; x < tableSize; ++x) {
      auto offset =
          (static_cast<size_t>(y) * static_cast<size_t>(tableSize) + static_cast<size_t>(x)) * 4;
      for (int channel = 0; channel < 2; ++channel) {
        auto hash = CellHash(x, y, channel);
        auto angle = (static_cast<float>(hash & 0x3ffU) + 0.5f) * (TwoPi / 1024.0f);
        table[offset + static_cast<size_t>(channel) * 2] = EncodeSigned(std::cos(angle));
        table[offset + static_cast<size_t>(channel) * 2 + 1] = EncodeSigned(std::sin(angle));
      }
    }
  }
  return table;
}

const std::vector<uint8_t>& TextureGrainGradientTable() {
  static const std::vector<uint8_t> table = BuildTextureGrainGradientTable();
  return table;
}

Point TextureGrainSeedOffset(uint32_t seed, int octave) {
  auto hash = MixBits(seed + static_cast<uint32_t>(octave + 1) * 0x85ebca6bU);
  auto x = static_cast<int>(hash & 0xffU);
  auto y = static_cast<int>((hash >> 8) & 0xffU);
  return Point::Make(static_cast<float>(x), static_cast<float>(y));
}

uint32_t TextureGrainSeed(uint32_t seed) {
  seed ^= seed >> 16;
  seed *= 0x7feb352dU;
  seed ^= seed >> 15;
  seed *= 0x846ca68bU;
  seed ^= seed >> 16;
  return 1U + seed % 16777215U;
}

}  // namespace tgfx
