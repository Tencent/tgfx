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
#include <array>
#include <utility>
#include "core/shaders/ColorFilterShader.h"
#include "tgfx/core/ColorFilter.h"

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

namespace {
using Band = std::pair<float, float>;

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

int ComputeLinearBucket(float density, float slope, float intercept) {
  density = std::max(0.0f, std::min(1.0f, density));
  auto value = slope * density + intercept;
  auto bucket = static_cast<int>(value + 0.5f);
  return std::max(0, std::min(99, bucket));
}

// The lower bucket is inclusive and the first bucket after the upper one is exclusive.
Band ComputeDarkBand(float density) {
  auto lower = ComputeLinearBucket(density, -25.0f, 25.0f);
  auto upper = ComputeLinearBucket(density, 24.0f, 25.0f);
  return {static_cast<float>(lower) / 100.0f, static_cast<float>(upper + 1) / 100.0f};
}

Band ComputeBrightBand(float density) {
  auto lower = ComputeLinearBucket(density, -24.0f, 74.0f);
  auto upper = ComputeLinearBucket(density, 25.0f, 74.0f);
  return {static_cast<float>(lower) / 100.0f, static_cast<float>(upper + 1) / 100.0f};
}

std::shared_ptr<ColorFilter> MakeBand(Band band) {
  // The lower bound is inclusive. A zero threshold would still discard transparent black.
  auto lower = band.first == 0 ? ColorFilter::Blend(Color::Black(), BlendMode::Src)
                               : ColorFilter::AlphaThreshold(band.first);
  auto upper = ColorFilter::AlphaThreshold(band.second);
  return ColorFilter::Blend(BlendMode::DstOut, std::move(lower), std::move(upper));
}

std::shared_ptr<ColorFilter> MakeColorBand(Band band, const Color& color) {
  return ColorFilter::Compose(MakeBand(band), ColorFilter::Blend(color, BlendMode::SrcIn));
}

std::shared_ptr<ColorFilter> FromLuma(std::shared_ptr<ColorFilter> filter) {
  return ColorFilter::Compose(ColorFilter::Matrix(NoiseLumaMatrix()), std::move(filter));
}

std::shared_ptr<Shader> ApplyNoiseFilter(std::shared_ptr<Shader> noise,
                                         std::shared_ptr<ColorFilter> filter) {
  // The fourth Perlin channel is data. The layer applies its own coverage after coloring.
  return ColorFilterShader::Make(std::move(noise), std::move(filter),
                                 ColorFilterShader::AlphaMode::FilterDirectly);
}
}  // namespace

std::shared_ptr<Shader> MakeNoiseBandShader(std::shared_ptr<Shader> noise, float density,
                                            const Color& color, NoiseBand band) {
  auto range = band == NoiseBand::Dark ? ComputeDarkBand(density) : ComputeBrightBand(density);
  return ApplyNoiseFilter(std::move(noise), FromLuma(MakeColorBand(range, color)));
}

std::shared_ptr<Shader> MakeDuoNoiseShader(std::shared_ptr<Shader> noise, float density,
                                           const Color& first, const Color& second) {
  auto dark = MakeColorBand(ComputeDarkBand(density), first);
  auto bright = MakeColorBand(ComputeBrightBand(density), second);
  auto colors = ColorFilter::Blend(BlendMode::SrcOver, std::move(dark), std::move(bright));
  return ApplyNoiseFilter(std::move(noise), FromLuma(std::move(colors)));
}

std::shared_ptr<Shader> MakeMultiNoiseShader(std::shared_ptr<Shader> noise, float density,
                                             float opacity) {
  auto mask = FromLuma(MakeBand(ComputeDarkBand(density)));
  auto contrast = ColorFilter::Matrix(NoiseContrastMatrix());
  auto masked = ColorFilter::Blend(BlendMode::DstIn, std::move(contrast), std::move(mask));
  auto alpha = ColorFilter::Matrix(NoiseAlphaMatrix(opacity));
  return ApplyNoiseFilter(std::move(noise),
                          ColorFilter::Compose(std::move(masked), std::move(alpha)));
}

}  // namespace tgfx
