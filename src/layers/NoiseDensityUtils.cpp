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

#include "layers/NoiseDensityUtils.h"
#include "tgfx/core/ColorFilter.h"

namespace tgfx {

std::array<float, 20> NoiseLumaMatrix() {
  // clang-format off
  return {
    0.0f,    0.0f,    0.0f,    0.0f, 0.0f,
    0.0f,    0.0f,    0.0f,    0.0f, 0.0f,
    0.0f,    0.0f,    0.0f,    0.0f, 0.0f,
    0.2126f, 0.7152f, 0.0722f, 0.0f, 0.0f,
  };
  // clang-format on
}

std::array<float, 20> NoiseContrastMatrix() {
  // clang-format off
  return {
     2.0f, 0.0f, 0.0f, 0.0f, -0.5f,
     0.0f, 2.0f, 0.0f, 0.0f, -0.5f,
     0.0f, 0.0f, 2.0f, 0.0f, -0.5f,
     0.0f, 0.0f, 0.0f, 1.0f,  0.0f,
  };
  // clang-format on
}

std::array<float, 20> NoiseAlphaMatrix(float opacity) {
  // clang-format off
  return {
    1.0f, 0.0f, 0.0f, 0.0f,       0.0f,
    0.0f, 1.0f, 0.0f, 0.0f,       0.0f,
    0.0f, 0.0f, 1.0f, 0.0f,       0.0f,
    0.0f, 0.0f, 0.0f, opacity, 0.0f,
  };
  // clang-format on
}

static int ComputeLinearBucket(float density, float slope, float intercept) {
  density = std::max(0.0f, std::min(1.0f, density));
  auto value = slope * density + intercept;
  auto bucket = static_cast<int>(value + 0.5f);
  return std::max(0, std::min(99, bucket));
}

NoiseBand ComputeDarkBand(float density) {
  auto lower = ComputeLinearBucket(density, -25.0f, 25.0f);
  auto upper = ComputeLinearBucket(density, 24.0f, 25.0f);
  return {static_cast<float>(lower) / 100.0f, static_cast<float>(upper + 1) / 100.0f};
}

NoiseBand ComputeBrightBand(float density) {
  auto lower = ComputeLinearBucket(density, -24.0f, 74.0f);
  auto upper = ComputeLinearBucket(density, 25.0f, 74.0f);
  return {static_cast<float>(lower) / 100.0f, static_cast<float>(upper + 1) / 100.0f};
}

static std::shared_ptr<ColorFilter> MakeLumaAlphaThresholdFilter(float threshold) {
  if (threshold <= 0.0f) {
    return nullptr;
  }
  return ColorFilter::Compose(ColorFilter::Matrix(NoiseLumaMatrix()),
                              ColorFilter::AlphaThreshold(threshold));
}

static std::shared_ptr<Shader> MakeDensityBandShader(std::shared_ptr<Shader> noiseShader,
                                                     NoiseBand band) {
  if (noiseShader == nullptr) {
    return nullptr;
  }
  auto lowerMaskFilter = MakeLumaAlphaThresholdFilter(band.first);
  auto upperMaskFilter = MakeLumaAlphaThresholdFilter(band.second);
  auto upperMask = noiseShader->makeWithColorFilter(std::move(upperMaskFilter));
  if (lowerMaskFilter == nullptr) {
    return Shader::MakeBlend(BlendMode::DstOut, Shader::MakeColorShader(Color::Black()),
                             std::move(upperMask));
  }
  auto lowerMask = noiseShader->makeWithColorFilter(std::move(lowerMaskFilter));
  return Shader::MakeBlend(BlendMode::DstOut, std::move(lowerMask), std::move(upperMask));
}

std::shared_ptr<Shader> MakeBrightDensityFilter(std::shared_ptr<Shader> noiseShader,
                                                float density) {
  return MakeDensityBandShader(std::move(noiseShader), ComputeBrightBand(density));
}

std::shared_ptr<Shader> MakeDarkDensityFilter(std::shared_ptr<Shader> noiseShader, float density) {
  return MakeDensityBandShader(std::move(noiseShader), ComputeDarkBand(density));
}

}  // namespace tgfx
