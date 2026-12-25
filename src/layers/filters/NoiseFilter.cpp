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

#include "tgfx/layers/filters/NoiseFilter.h"
#include <utility>
#include "core/images/FilterImage.h"
#include "layers/NoiseDensityUtils.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Shader.h"

namespace tgfx {

// Shifts the sampling origin of the shader by (shiftX, shiftY) pixels. When the input image is
// clipped, the shift compensates for the offset so the noise pattern remains anchored relative to
// the full content bounds rather than the clipped input image origin.
static std::shared_ptr<Shader> ShiftShader(std::shared_ptr<Shader> shader, float shiftX,
                                           float shiftY) {
  if (shader == nullptr) {
    return nullptr;
  }
  return shader->makeWithMatrix(Matrix::MakeTrans(shiftX, shiftY));
}

// --- NoiseFilter base ---

NoiseFilter::NoiseFilter(float size, float density, float seed, BlendMode blendMode)
    : _size(size), _density(std::max(0.0f, std::min(1.0f, density))), _seed(seed),
      _blendMode(blendMode) {
}

std::shared_ptr<MonoNoiseFilter> NoiseFilter::MakeMono(float size, float density,
                                                       const Color& color, float seed,
                                                       BlendMode blendMode) {
  if (size <= 0) {
    return nullptr;
  }
  return std::shared_ptr<MonoNoiseFilter>(
      new MonoNoiseFilter(size, density, color, seed, blendMode));
}

std::shared_ptr<DuoNoiseFilter> NoiseFilter::MakeDuo(float size, float density,
                                                     const Color& firstColor,
                                                     const Color& secondColor, float seed,
                                                     BlendMode blendMode) {
  if (size <= 0) {
    return nullptr;
  }
  return std::shared_ptr<DuoNoiseFilter>(
      new DuoNoiseFilter(size, density, firstColor, secondColor, seed, blendMode));
}

std::shared_ptr<MultiNoiseFilter> NoiseFilter::MakeMulti(float size, float density, float opacity,
                                                         float seed, BlendMode blendMode) {
  if (size <= 0) {
    return nullptr;
  }
  return std::shared_ptr<MultiNoiseFilter>(
      new MultiNoiseFilter(size, density, opacity, seed, blendMode));
}

void NoiseFilter::setSize(float size) {
  if (_size == size || size <= 0) {
    return;
  }
  _size = size;
  invalidateFilter();
}

void NoiseFilter::setDensity(float density) {
  density = std::max(0.0f, std::min(1.0f, density));
  if (_density == density) {
    return;
  }
  _density = density;
  invalidateFilter();
}

void NoiseFilter::setSeed(float seed) {
  if (_seed == seed) {
    return;
  }
  _seed = seed;
  invalidateFilter();
}

void NoiseFilter::setBlendMode(BlendMode blendMode) {
  if (_blendMode == blendMode) {
    return;
  }
  _blendMode = blendMode;
  invalidateFilter();
}

void NoiseFilter::onInvalidateFilter() {
  baseDirty = true;
  cachedBaseShader = nullptr;
}

std::shared_ptr<Shader> NoiseFilter::buildAtShift(float scale, const Point& shift) {
  if (baseDirty || cachedScale != scale) {
    cachedBaseShader = onBuildBaseShader(scale);
    cachedScale = scale;
    baseDirty = false;
  }
  if (cachedBaseShader == nullptr) {
    return nullptr;
  }
  return ShiftShader(cachedBaseShader, shift.x, shift.y);
}

std::shared_ptr<Image> NoiseFilter::onFilterImage(std::shared_ptr<Image> input, float scale,
                                                  const Rect& contentBounds, Point* offset) {
  if (input == nullptr) {
    return nullptr;
  }
  if (_density == 0.0f) {
    return input;
  }
  // The renderer maps the stable layer anchor into the current source image.
  auto shift = Point::Make(contentBounds.centerX(), contentBounds.centerY());
  auto noiseShader = buildAtShift(scale, shift);
  if (noiseShader == nullptr) {
    return input;
  }
  // Step 1: Clip the noise to the content alpha region using SrcIn, producing a noise-only image
  // shaped by the content.
  auto clipFilter = ImageFilter::Blend(BlendMode::SrcIn, std::move(noiseShader));
  if (clipFilter == nullptr) {
    return input;
  }
  auto clippedNoise = FilterImage::MakeFrom(input, std::move(clipFilter));
  if (clippedNoise == nullptr) {
    return input;
  }
  // Step 2: Composite the clipped noise with the original content using the user-specified blend
  // mode. This two-step approach ensures the noise is always constrained to the content alpha
  // while the blend mode controls how the noise interacts with the content color.
  auto noiseImageShader = Shader::MakeImageShader(std::move(clippedNoise));
  if (noiseImageShader == nullptr) {
    return input;
  }
  auto compositeFilter = ImageFilter::Blend(_blendMode, std::move(noiseImageShader));
  if (compositeFilter == nullptr) {
    return input;
  }
  auto result =
      FilterImage::MakeFrom(std::move(input), std::move(compositeFilter), offset, nullptr);
  // Rasterize the filter result so that chained noise filters do not accumulate deeply nested
  // fragment processor trees that exceed GPU sampler limits.
  if (result != nullptr) {
    auto rasterized = result->makeRasterized();
    if (rasterized != nullptr) {
      return rasterized;
    }
  }
  return result;
}

// --- MonoNoiseFilter ---

MonoNoiseFilter::MonoNoiseFilter(float size, float density, const Color& color, float seed,
                                 BlendMode blendMode)
    : NoiseFilter(size, density, seed, blendMode), _color(color) {
}

void MonoNoiseFilter::setColor(const Color& color) {
  if (_color == color) {
    return;
  }
  _color = color;
  invalidateFilter();
}

std::shared_ptr<Shader> MonoNoiseFilter::onBuildBaseShader(float scale) {
  return MakeMonoNoiseOverlayShader(_size, scale, _seed, _density, _color);
}

// --- DuoNoiseFilter ---

DuoNoiseFilter::DuoNoiseFilter(float size, float density, const Color& firstColor,
                               const Color& secondColor, float seed, BlendMode blendMode)
    : NoiseFilter(size, density, seed, blendMode), _firstColor(firstColor),
      _secondColor(secondColor) {
}

void DuoNoiseFilter::setFirstColor(const Color& color) {
  if (_firstColor == color) {
    return;
  }
  _firstColor = color;
  invalidateFilter();
}

void DuoNoiseFilter::setSecondColor(const Color& color) {
  if (_secondColor == color) {
    return;
  }
  _secondColor = color;
  invalidateFilter();
}

std::shared_ptr<Shader> DuoNoiseFilter::onBuildBaseShader(float scale) {
  return MakeDuoNoiseOverlayShader(_size, scale, _seed, _density, _firstColor, _secondColor);
}

// --- MultiNoiseFilter ---

MultiNoiseFilter::MultiNoiseFilter(float size, float density, float opacity, float seed,
                                   BlendMode blendMode)
    : NoiseFilter(size, density, seed, blendMode),
      _opacity(std::max(0.0f, std::min(1.0f, opacity))) {
}

void MultiNoiseFilter::setOpacity(float opacity) {
  opacity = std::max(0.0f, std::min(1.0f, opacity));
  if (_opacity == opacity) {
    return;
  }
  _opacity = opacity;
  invalidateFilter();
}

std::shared_ptr<Shader> MultiNoiseFilter::onBuildBaseShader(float scale) {
  return MakeMultiNoiseOverlayShader(_size, scale, _seed, _density, _opacity);
}

}  // namespace tgfx
