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

#include "tgfx/layers/filters/TextureFilter.h"
#include <cmath>
#include "core/filters/TextureImageFilter.h"
#include "core/images/FilterImage.h"

namespace tgfx {

namespace {

bool IsValidParameter(float value) {
  return std::isfinite(value) && value >= 0.0f;
}

}  // namespace

std::shared_ptr<TextureFilter> TextureFilter::Make(float sizeX, float sizeY, float radius,
                                                   uint32_t seed, bool preserveInputAlpha) {
  if (!IsValidParameter(sizeX) || !IsValidParameter(sizeY) || !IsValidParameter(radius)) {
    return nullptr;
  }
  return std::shared_ptr<TextureFilter>(
      new TextureFilter(sizeX, sizeY, radius, seed, preserveInputAlpha));
}

TextureFilter::TextureFilter(float sizeX, float sizeY, float radius, uint32_t seed,
                             bool preserveInputAlpha)
    : _sizeX(sizeX), _sizeY(sizeY), _radius(radius), _seed(seed),
      _preserveInputAlpha(preserveInputAlpha) {
}

void TextureFilter::setSizeX(float value) {
  if (!IsValidParameter(value)) {
    return;
  }
  if (_sizeX == value) {
    return;
  }
  _sizeX = value;
  invalidateFilter();
}

void TextureFilter::setSizeY(float value) {
  if (!IsValidParameter(value)) {
    return;
  }
  if (_sizeY == value) {
    return;
  }
  _sizeY = value;
  invalidateFilter();
}

void TextureFilter::setRadius(float value) {
  if (!IsValidParameter(value)) {
    return;
  }
  if (_radius == value) {
    return;
  }
  _radius = value;
  invalidateFilter();
}

void TextureFilter::setSeed(uint32_t value) {
  if (_seed == value) {
    return;
  }
  _seed = value;
  invalidateFilter();
}

void TextureFilter::setPreserveInputAlpha(bool value) {
  if (_preserveInputAlpha == value) {
    return;
  }
  _preserveInputAlpha = value;
  invalidateFilter();
}

Rect TextureFilter::filterBounds(const Rect& srcRect, float contentScale, MapDirection direction) {
  if (!std::isfinite(contentScale) || contentScale <= 0.0f) {
    return srcRect;
  }
  auto params = MakeTextureGrainParams(_sizeX, _sizeY, _radius, Point::Zero(), _seed, contentScale,
                                       _preserveInputAlpha);
  TextureImageFilter filter(params);
  return filter.filterBounds(srcRect, direction);
}

Rect TextureFilter::filterBoundsExact(const Rect& srcRect, float contentScale,
                                      MapDirection direction) {
  if (!std::isfinite(contentScale) || contentScale <= 0.0f) {
    return srcRect;
  }
  auto params = MakeTextureGrainParams(_sizeX, _sizeY, _radius, Point::Zero(), _seed, contentScale,
                                       _preserveInputAlpha);
  TextureImageFilter filter(params);
  return filter.filterBoundsExact(srcRect, direction);
}

std::shared_ptr<Image> TextureFilter::onFilterImage(std::shared_ptr<Image> input, float scale,
                                                    const Rect& contentBounds,
                                                    const Point& inputOrigin, Point* offset) {
  if (input == nullptr || !std::isfinite(scale) || scale <= 0.0f) {
    return input;
  }
  // Map the stable layer anchor into the current source image.
  auto center =
      Point::Make(contentBounds.centerX() - inputOrigin.x, contentBounds.centerY() - inputOrigin.y);
  auto params =
      MakeTextureGrainParams(_sizeX, _sizeY, _radius, center, _seed, scale, _preserveInputAlpha);
  auto filter = std::make_shared<TextureImageFilter>(params);
  return FilterImage::MakeFrom(std::move(input), std::move(filter), offset, nullptr);
}

}  // namespace tgfx
