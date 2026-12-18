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
#include "layers/NoiseFilterMath.h"
#include "layers/shaders/NoiseOverlayShader.h"

namespace tgfx {

// Rotates the noise lattice against the pixel grid. Without it, pixel centers land on lattice
// points whenever 1 / (size * scale) is an integer, which makes gradient noise evaluate to a
// constant and the whole layer vanish after density banding. The angle is fixed in content space,
// so the pattern keeps the same orientation at every zoom level.
static constexpr float NOISE_LATTICE_ROTATION = 37.0f;

std::shared_ptr<Shader> MakeNoiseShader(float size, float scale, float seed) {
  auto freq = 1.0f / (size * scale);
  auto shader = Shader::MakeFractalNoise(freq, freq, 3, seed);
  if (shader == nullptr) {
    return nullptr;
  }
  return shader->makeWithMatrix(Matrix::MakeRotate(NOISE_LATTICE_ROTATION));
}

int ComputeLinearBucket(float density, float slope, float intercept) {
  density = std::max(0.0f, std::min(1.0f, density));
  auto value = slope * density + intercept;
  auto bucket = static_cast<int>(value + 0.5f);
  return std::max(0, std::min(99, bucket));
}

std::pair<int, int> ComputeDarkBandBuckets(float density) {
  auto lower = ComputeLinearBucket(density, -25.0f, 25.0f);
  auto upper = ComputeLinearBucket(density, 24.0f, 25.0f);
  return {lower, upper};
}

std::pair<int, int> ComputeBrightBandBuckets(float density) {
  auto lower = ComputeLinearBucket(density, -24.0f, 74.0f);
  auto upper = ComputeLinearBucket(density, 25.0f, 74.0f);
  return {lower, upper};
}

static std::pair<float, float> ComputeBandThresholds(int lowerBucket, int upperBucket) {
  auto lowerThreshold = static_cast<float>(std::max(0, std::min(99, lowerBucket))) / 100.0f;
  auto upperThreshold = static_cast<float>(std::max(0, std::min(100, upperBucket + 1))) / 100.0f;
  return {lowerThreshold, upperThreshold};
}

std::pair<float, float> ComputeDarkBandThresholds(float density) {
  auto buckets = ComputeDarkBandBuckets(density);
  return ComputeBandThresholds(buckets.first, buckets.second);
}

std::pair<float, float> ComputeBrightBandThresholds(float density) {
  auto buckets = ComputeBrightBandBuckets(density);
  return ComputeBandThresholds(buckets.first, buckets.second);
}

std::shared_ptr<ColorFilter> MakeLumaAlphaThresholdFilter(float threshold) {
  if (threshold <= 0.0f) {
    return nullptr;
  }
  auto lumaFilter = ColorFilter::Matrix(NoiseLumaMatrix());
  auto thresholdFilter = ColorFilter::AlphaThreshold(threshold);
  return ColorFilter::Compose(lumaFilter, thresholdFilter);
}

std::shared_ptr<Shader> MakeDensityBandShader(std::shared_ptr<Shader> noiseShader, int lowerBucket,
                                              int upperBucket) {
  if (noiseShader == nullptr || lowerBucket < 0 || upperBucket < lowerBucket) {
    return nullptr;
  }
  auto thresholds = ComputeBandThresholds(lowerBucket, upperBucket);
  auto lowerThreshold = thresholds.first;
  auto upperThreshold = thresholds.second;
  auto lowerMaskFilter = MakeLumaAlphaThresholdFilter(lowerThreshold);
  auto upperMaskFilter = MakeLumaAlphaThresholdFilter(upperThreshold);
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
  auto buckets = ComputeBrightBandBuckets(density);
  return MakeDensityBandShader(std::move(noiseShader), buckets.first, buckets.second);
}

std::shared_ptr<Shader> MakeDarkDensityFilter(std::shared_ptr<Shader> noiseShader, float density) {
  auto buckets = ComputeDarkBandBuckets(density);
  return MakeDensityBandShader(std::move(noiseShader), buckets.first, buckets.second);
}

std::shared_ptr<Shader> MakeMonoNoiseOverlayShader(float size, float scale, float seed,
                                                   float density, const Color& color) {
  auto thresholds = ComputeDarkBandThresholds(density);
  NoiseOverlayParams params = {};
  params.mode = NoiseOverlayMode::Mono;
  params.darkLowerThreshold = thresholds.first;
  params.darkUpperThreshold = thresholds.second;
  return NoiseOverlayShader::Make(size, scale, seed, params, color);
}

std::shared_ptr<Shader> MakeDuoNoiseOverlayShader(float size, float scale, float seed,
                                                  float density, const Color& firstColor,
                                                  const Color& secondColor) {
  auto darkThresholds = ComputeDarkBandThresholds(density);
  auto brightThresholds = ComputeBrightBandThresholds(density);
  NoiseOverlayParams params = {};
  params.mode = NoiseOverlayMode::Duo;
  params.darkLowerThreshold = darkThresholds.first;
  params.darkUpperThreshold = darkThresholds.second;
  params.brightLowerThreshold = brightThresholds.first;
  params.brightUpperThreshold = brightThresholds.second;
  return NoiseOverlayShader::Make(size, scale, seed, params, firstColor, secondColor);
}

std::shared_ptr<Shader> MakeMultiNoiseOverlayShader(float size, float scale, float seed,
                                                    float density, float opacity) {
  auto thresholds = ComputeDarkBandThresholds(density);
  NoiseOverlayParams params = {};
  params.mode = NoiseOverlayMode::Multi;
  params.darkLowerThreshold = thresholds.first;
  params.darkUpperThreshold = thresholds.second;
  params.opacity = opacity;
  return NoiseOverlayShader::Make(size, scale, seed, params, Color::Transparent());
}

}  // namespace tgfx
