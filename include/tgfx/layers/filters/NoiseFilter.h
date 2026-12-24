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

#include "tgfx/core/Color.h"
#include "tgfx/layers/filters/LayerFilter.h"

namespace tgfx {

class MonoNoiseFilter;
class DuoNoiseFilter;
class MultiNoiseFilter;

/**
 * NoiseFilter overlays procedural noise on its input image using the specified blend mode. The
 * noise is generated using the Perlin fractal noise algorithm. The noise pattern is anchored to
 * the layer content bounds center so that it remains stable as the input image is clipped or the
 * layer is rendered into different surfaces. Only pixels with non-zero alpha in the source image
 * are affected. Three noise modes are available: Mono (single color), Duo (two complementary
 * colors), and Multi (preserving original noise RGB with enhanced contrast).
 */
class NoiseFilter : public LayerFilter {
 public:
  /**
   * Creates a single-color noise filter. Noise pixels are filled with the specified color, and the
   * color's alpha serves as the noise opacity.
   * @param size      The noise grain size. Larger values produce coarser grains. Must be positive.
   * @param density   The noise density in [0, 1]. Controls the proportion of visible noise pixels.
   * @param color     The noise color. The alpha component controls the noise opacity.
   * @param seed      The random seed for the noise pattern.
   * @param blendMode The blend mode used to composite the noise with the source image.
   */
  static std::shared_ptr<MonoNoiseFilter> MakeMono(float size, float density, const Color& color,
                                                   float seed = 0.0f,
                                                   BlendMode blendMode = BlendMode::SrcOver);

  /**
   * Creates a dual-color noise filter. The noise source is split into two complementary regions,
   * each filled with a different color.
   * @param size         The noise grain size. Larger values produce coarser grains. Must be
   *                     positive.
   * @param density      The noise density in [0, 1]. Controls the proportion of visible noise
   *                     pixels.
   * @param firstColor   The first noise color. The alpha component controls its opacity.
   * @param secondColor  The second noise color. The alpha component controls its opacity.
   * @param seed         The random seed for the noise pattern.
   * @param blendMode    The blend mode used to composite the noise with the source image.
   */
  static std::shared_ptr<DuoNoiseFilter> MakeDuo(float size, float density, const Color& firstColor,
                                                 const Color& secondColor, float seed = 0.0f,
                                                 BlendMode blendMode = BlendMode::SrcOver);

  /**
   * Creates a multi-color noise filter that preserves the original Perlin noise RGB values with
   * enhanced contrast.
   * @param size      The noise grain size. Larger values produce coarser grains. Must be positive.
   * @param density   The noise density in [0, 1]. Controls the proportion of visible noise pixels.
   * @param opacity   The overall noise opacity in [0, 1].
   * @param seed      The random seed for the noise pattern.
   * @param blendMode The blend mode used to composite the noise with the source image.
   */
  static std::shared_ptr<MultiNoiseFilter> MakeMulti(float size, float density, float opacity,
                                                     float seed = 0.0f,
                                                     BlendMode blendMode = BlendMode::SrcOver);

  /**
   * The noise grain size. Larger values produce coarser grains.
   */
  float size() const {
    return _size;
  }

  /**
   * Sets the noise grain size. Must be positive.
   */
  void setSize(float size);

  /**
   * The noise density in [0, 1].
   */
  float density() const {
    return _density;
  }

  /**
   * Sets the noise density. Values are clamped to [0, 1].
   */
  void setDensity(float density);

  /**
   * The random seed for the noise pattern.
   */
  float seed() const {
    return _seed;
  }

  /**
   * Sets the random seed.
   */
  void setSeed(float seed);

  /**
   * The blend mode used to composite the noise with the source image.
   */
  BlendMode blendMode() const {
    return _blendMode;
  }

  /**
   * Sets the blend mode.
   */
  void setBlendMode(BlendMode blendMode);

 protected:
  NoiseFilter(float size, float density, float seed, BlendMode blendMode);

  std::shared_ptr<Image> onFilterImage(std::shared_ptr<Image> input, float scale,
                                       const Rect& contentBounds, Point* offset) override;

  void onInvalidateFilter() override;

  bool requiresOutputPixelGrid() const override {
    return _density > 0;
  }

  /**
   * Subclasses override this method to construct the per-scale noise shader anchored to the
   * shader-local origin. The returned shader is cached and reused across geometry-only changes.
   */
  virtual std::shared_ptr<Shader> onBuildBaseShader(float scale) = 0;

  /**
   * Returns the noise shader anchored at the given shift in input image pixel space. The default
   * implementation translates the cached base shader; subclasses with more complex caching may
   * override this.
   */
  virtual std::shared_ptr<Shader> buildAtShift(float scale, const Point& shift);

  float _size = 4.0f;
  float _density = 0.5f;
  float _seed = 0.0f;
  BlendMode _blendMode = BlendMode::SrcOver;

 private:
  std::shared_ptr<Shader> cachedBaseShader = nullptr;
  float cachedScale = -1.0f;
  bool baseDirty = true;

  friend class Layer;
};

/**
 * MonoNoiseFilter adds a single-color noise overlay to the input image.
 */
class MonoNoiseFilter : public NoiseFilter {
 public:
  /**
   * The noise color. The alpha component controls the noise opacity.
   */
  Color color() const {
    return _color;
  }

  /**
   * Sets the noise color.
   */
  void setColor(const Color& color);

 protected:
  Type type() const override {
    return Type::MonoNoiseFilter;
  }

  std::shared_ptr<Shader> onBuildBaseShader(float scale) override;

 private:
  MonoNoiseFilter(float size, float density, const Color& color, float seed, BlendMode blendMode);

  Color _color = Color::Black();

  friend class NoiseFilter;
};

/**
 * DuoNoiseFilter adds a dual-color noise overlay to the input image. The noise source is split into
 * two complementary regions, each filled with a different color.
 */
class DuoNoiseFilter : public NoiseFilter {
 public:
  /**
   * The first noise color. The alpha component controls its opacity.
   */
  Color firstColor() const {
    return _firstColor;
  }

  /**
   * Sets the first noise color.
   */
  void setFirstColor(const Color& color);

  /**
   * The second noise color. The alpha component controls its opacity.
   */
  Color secondColor() const {
    return _secondColor;
  }

  /**
   * Sets the second noise color.
   */
  void setSecondColor(const Color& color);

 protected:
  Type type() const override {
    return Type::DuoNoiseFilter;
  }

  std::shared_ptr<Shader> onBuildBaseShader(float scale) override;

  std::shared_ptr<Shader> buildAtShift(float scale, const Point& shift) override;

  void onInvalidateFilter() override;

 private:
  DuoNoiseFilter(float size, float density, const Color& firstColor, const Color& secondColor,
                 float seed, BlendMode blendMode);

  Color _firstColor = Color::Black();
  Color _secondColor = Color::White();

  std::shared_ptr<Shader> cachedDarkBase = nullptr;
  std::shared_ptr<Shader> cachedBrightBase = nullptr;
  float cachedDuoScale = -1.0f;
  bool duoDirty = true;

  friend class NoiseFilter;
};

/**
 * MultiNoiseFilter adds a multi-color noise overlay to the input image. The original Perlin noise
 * RGB values are preserved with enhanced contrast.
 */
class MultiNoiseFilter : public NoiseFilter {
 public:
  /**
   * The overall noise opacity in [0, 1].
   */
  float opacity() const {
    return _opacity;
  }

  /**
   * Sets the overall noise opacity. Values are clamped to [0, 1].
   */
  void setOpacity(float opacity);

 protected:
  Type type() const override {
    return Type::MultiNoiseFilter;
  }

  std::shared_ptr<Shader> onBuildBaseShader(float scale) override;

 private:
  MultiNoiseFilter(float size, float density, float opacity, float seed, BlendMode blendMode);

  float _opacity = 0.15f;

  friend class NoiseFilter;
};

}  // namespace tgfx
