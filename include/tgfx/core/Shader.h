/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include <memory>
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/SamplingOptions.h"
#include "tgfx/core/TileMode.h"

namespace tgfx {
class BytesKey;
class FragmentProcessor;

/**
 * Shaders specify the source color(s) for what is being drawn. If a paint has no shader, then the
 * paint's color is used. If the paint has a shader, then the shader's color(s) are used instead,
 * but they are modulated by the paint's alpha.
 */
class Shader {
 public:
  /**
   * Creates a shader that draws the specified color.
   * @param color  the color in sRGB gamut, may exceed 0-1.
   */
  static std::shared_ptr<Shader> MakeColorShader(Color color);

  /**
   * Creates a shader that draws the specified image.
   */
  static std::shared_ptr<Shader> MakeImageShader(std::shared_ptr<Image> image,
                                                 TileMode tileModeX = TileMode::Clamp,
                                                 TileMode tileModeY = TileMode::Clamp,
                                                 const SamplingOptions& sampling = {});

  /**
   * Creates a shader that blends the two specified shaders.
   */
  static std::shared_ptr<Shader> MakeBlend(BlendMode mode, std::shared_ptr<Shader> dst,
                                           std::shared_ptr<Shader> src);

  /**
   * Returns a shader that generates a linear gradient between the two specified points. The color
   * gradient is aligned with the line connecting the two points.
   * @param startPoint The start point for the gradient.
   * @param endPoint The end point for the gradient.
   * @param colors The array of colors in sRGB gamut, may exceed 0-1, to be distributed between
   * the two points.
   * @param positions Maybe empty. The relative position of each corresponding color in the color
   * array. If this is empty, the colors are distributed evenly between the start and end point.
   * If this is not empty, the values must begin with 0, end with 1.0, and intermediate values must
   * be strictly increasing.
   */
  static std::shared_ptr<Shader> MakeLinearGradient(const Point& startPoint, const Point& endPoint,
                                                    const std::vector<Color>& colors,
                                                    const std::vector<float>& positions = {});

  /**
   * Returns a shader that generates a radial gradient given the center and radius. The color
   * gradient is drawn from the center point to the edge of the radius.
   * @param center The center of the circle for this gradient
   * @param radius Must be positive. The radius of the circle for this gradient.
   * @param colors The array of colors in sRGB gamut, may exceed 0-1, to be distributed between
   * the center and edge of the circle.
   * @param positions Maybe empty. The relative position of each corresponding color in the color
   * array. If this is empty, the colors are distributed evenly between the start and end point.
   * If this is not empty, the values must begin with 0, end with 1.0, and intermediate values must
   * be strictly increasing.
   */
  static std::shared_ptr<Shader> MakeRadialGradient(const Point& center, float radius,
                                                    const std::vector<Color>& colors,
                                                    const std::vector<float>& positions = {});

  /**
   * Returns a shader that generates a conic gradient given a center point and an angular range.
   * The color gradient is drawn from the start angle to the end angle, wrapping around the center
   * point.
   * @param center The center of the circle for this gradient
   * @param startAngle Start of the angular range, corresponding to pos == 0.
   * @param endAngle End of the angular range, corresponding to pos == 1.
   * @param colors The array of colors in sRGB gamut, may exceed 0-1, to be distributed around the
   * center, within the gradient angle range.
   * @param positions Maybe empty. The relative position of each corresponding color in the color
   * array. If this is empty, the colors are distributed evenly between the start and end point.
   * If this is not empty, the values must begin with 0, end with 1.0, and intermediate values must
   * be strictly increasing.
   */
  static std::shared_ptr<Shader> MakeConicGradient(const Point& center, float startAngle,
                                                   float endAngle, const std::vector<Color>& colors,
                                                   const std::vector<float>& positions = {});

  /**
   * Returns a shader that generates a diamond gradient given the center and radius. The color
   * gradient is drawn from the center point to the vertices of the diamond.
   * @param center The center of the diamond for this gradient
   * @param radius Must be positive. The distance from the center to a vertex of the diamond.
   * @param colors The array of colors in sRGB gamut, may exceed 0-1, to be distributed between
   * the center and edge of the circle.
   * @param positions Maybe empty. The relative position of each corresponding color in the color
   * array. If this is empty, the colors are distributed evenly between the start and end point.
   * If this is not empty, the values must begin with 0, end with 1.0, and intermediate values must
   * be strictly increasing.
   */
  static std::shared_ptr<Shader> MakeDiamondGradient(const Point& center, float radius,
                                                     const std::vector<Color>& colors,
                                                     const std::vector<float>& positions = {});

  /**
   * Creates a shader that generates fractal noise using the Perlin noise algorithm. The noise is
   * generated in all four RGBA channels independently, but the alpha channel is always set to 1.0
   * (fully opaque) to avoid premultiplied-alpha artifacts. The output values are in the [0, 1]
   * range. Returns nullptr if any argument is not finite, if either base frequency is not strictly
   * positive, or if numOctaves is less than 1.
   * @param baseFrequencyX  The noise frequency in the X direction, must be finite and positive.
   * @param baseFrequencyY  The noise frequency in the Y direction, must be finite and positive.
   * @param numOctaves      The number of octaves, clamped to [1, 255].
   * @param seed            The random seed for generating the noise pattern, must be finite.
   * @param tileSize        If non-null and non-empty, the noise will tile seamlessly with the given
   *                        size.
   */
  static std::shared_ptr<Shader> MakeFractalNoise(float baseFrequencyX, float baseFrequencyY,
                                                  int numOctaves, float seed,
                                                  const ISize* tileSize = nullptr);

  /**
   * Creates a shader that generates turbulence using the Perlin noise algorithm. Turbulence is
   * similar to fractal noise but takes the absolute value of each octave, producing sharper
   * patterns. The alpha channel is always set to 1.0 (fully opaque). Returns nullptr under the same
   * conditions as MakeFractalNoise.
   * @param baseFrequencyX  The noise frequency in the X direction, must be finite and positive.
   * @param baseFrequencyY  The noise frequency in the Y direction, must be finite and positive.
   * @param numOctaves      The number of octaves, clamped to [1, 255].
   * @param seed            The random seed for generating the noise pattern, must be finite.
   * @param tileSize        If non-null and non-empty, the noise will tile seamlessly with the given
   *                        size.
   */
  static std::shared_ptr<Shader> MakeTurbulence(float baseFrequencyX, float baseFrequencyY,
                                                int numOctaves, float seed,
                                                const ISize* tileSize = nullptr);

  virtual ~Shader() = default;

  /**
   * Returns true if the shader is guaranteed to produce only opaque colors, subject to the Paint
   * using the shader to apply an opaque alpha value. Subclasses should override this to allow some
   * optimizations.
   */
  virtual bool isOpaque() const {
    return false;
  }

  /**
   * Returns true if the shader is backed by a single image.
   */
  virtual bool isAImage() const {
    return false;
  }

  /**
   * If the shader has a constant color, this method returns true and updates the color parameter.
   * Otherwise, it returns false and leaves the color parameter unchanged.
   */
  virtual bool asColor(Color*) const {
    return false;
  }

  /**
   * Returns a shader that will apply the specified viewMatrix to this shader when drawing. The
   * specified matrix will be applied after any matrix associated with this shader.
   */
  virtual std::shared_ptr<Shader> makeWithMatrix(const Matrix& viewMatrix) const;

  /**
   * Create a new shader that produces the same colors as invoking this shader and then applying
   * the ColorFilter.
   */
  std::shared_ptr<Shader> makeWithColorFilter(std::shared_ptr<ColorFilter> colorFilter) const;

 protected:
  enum class Type { Color, ColorFilter, Image, Blend, Matrix, Gradient, PerlinNoise, Custom };

  /**
   * Returns the type of this shader.
   */
  virtual Type type() const = 0;

  /**
   * Returns true if the specified shader is equivalent to this Shader.
   */
  virtual bool isEqual(const Shader* shader) const = 0;

  std::weak_ptr<Shader> weakThis;

  virtual PlacementPtr<FragmentProcessor> asFragmentProcessor(
      const FPArgs& args, const Matrix* uvMatrix,
      const std::shared_ptr<ColorSpace>& dstColorSpace = nullptr) const = 0;

  /**
   * Appends this shader's type tag and all rendering parameters, including nested resources.
   * @param key The destination. Existing entries are preserved.
   * @return True for a complete description. On failure, discard the entire key, including
   * any partial writes. The default disables cross-instance reuse of the containing picture.
   */
  virtual bool writeKey(BytesKey* /*key*/) const {
    return false;
  }

  friend class OpsCompositor;
  friend class ShaderMaskFilter;
  friend class ColorFilterShader;
  friend class BlendImageFilter;
  friend class BlendShader;
  friend class MatrixShader;
  friend class FragmentProcessor;
  friend class Picture;
  friend class Types;
};
}  // namespace tgfx
