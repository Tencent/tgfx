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

#include <cstdint>
#include "tgfx/layers/filters/LayerFilter.h"

namespace tgfx {

/**
 * Displaces rendered layer content with a deterministic procedural texture.
 *
 * Add with Layer::setFilters(). Sizes and radius are in layer-local units. Larger sizes produce
 * coarser grain. A zero size or zero radius makes the filter an identity operation. Numeric
 * combinations whose shader coordinates or sampling bounds cannot be represented are also rendered
 * as identity. When the input can be evaluated on demand, such as a Picture, the filter
 * materializes only the source region required by the current draw. Inputs that must be uploaded
 * as a whole still require their full dimensions to fit within the backend texture limit. If the
 * required region exceeds the backend texture limit, the affected draw is skipped and an error is
 * logged.
 */
class TextureFilter : public LayerFilter {
 public:
  /**
   * @param sizeX Non-negative horizontal size; zero disables the texture.
   * @param sizeY Non-negative vertical size; zero disables the texture.
   * @param radius Non-negative displacement radius; zero disables the texture.
   * @param seed Texture pattern selector.
   * @param preserveInputAlpha Preserve the input alpha. Transparent displaced samples smoothly
   * converge to the undisplaced input color.
   * @return nullptr if any numeric parameter is negative, NaN, or infinite.
   */
  static std::shared_ptr<TextureFilter> Make(float sizeX, float sizeY, float radius,
                                             uint32_t seed = 0, bool preserveInputAlpha = true);

  /**
   * Returns the horizontal texture size in layer-local units. Larger values produce coarser
   * horizontal grain.
   */
  float sizeX() const {
    return _sizeX;
  }

  /**
   * Sets the horizontal texture size in layer-local units. Zero disables the filter. Negative, NaN,
   * and infinite values are ignored.
   */
  void setSizeX(float value);

  /**
   * Returns the vertical texture size in layer-local units. Larger values produce coarser vertical
   * grain.
   */
  float sizeY() const {
    return _sizeY;
  }

  /**
   * Sets the vertical texture size in layer-local units. Zero disables the filter. Negative, NaN,
   * and infinite values are ignored.
   */
  void setSizeY(float value);

  /**
   * Returns the displacement radius in layer-local units.
   */
  float radius() const {
    return _radius;
  }

  /**
   * Sets the displacement radius in layer-local units. Zero disables the filter. Negative, NaN, and
   * infinite values are ignored.
   */
  void setRadius(float value);

  /**
   * Returns the seed used to select the deterministic noise pattern.
   */
  uint32_t seed() const {
    return _seed;
  }

  /**
   * Sets the seed used to select the deterministic noise pattern.
   */
  void setSeed(uint32_t value);

  /**
   * Returns whether the filter preserves the input image alpha and smoothly converges displaced
   * colors in transparent regions to the original sample.
   */
  bool preserveInputAlpha() const {
    return _preserveInputAlpha;
  }

  /**
   * Sets whether the filter preserves the input image alpha and smoothly converges displaced
   * colors in transparent regions to the original sample.
   */
  void setPreserveInputAlpha(bool value);

  Rect filterBounds(const Rect& srcRect, float contentScale,
                    MapDirection direction = MapDirection::Forward) override;

 protected:
  Type type() const override {
    return Type::TextureFilter;
  }

  bool isWindowInvariant() const override {
    return true;
  }

  std::shared_ptr<Image> onFilterImage(std::shared_ptr<Image> input, float scale,
                                       const Rect& contentBounds, Point* offset) override;

 private:
  TextureFilter(float sizeX, float sizeY, float radius, uint32_t seed, bool preserveInputAlpha);

  float _sizeX = 25.0f;
  float _sizeY = 25.0f;
  float _radius = 20.0f;
  uint32_t _seed = 0;
  bool _preserveInputAlpha = true;
};

}  // namespace tgfx
