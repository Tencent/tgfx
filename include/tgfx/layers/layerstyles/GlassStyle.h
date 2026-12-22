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

#include <algorithm>
#include <cmath>
#include "tgfx/core/Image.h"
#include "tgfx/core/Rect.h"
#include "tgfx/layers/layerstyles/LayerStyle.h"

namespace tgfx {

class GlassRefractionImageFilter;
struct GlassUDFRequest;
enum class GlassShapeType;
struct GlassRefractionParams;

/**
 * GlassStyle simulates the physical behavior of light passing through a glass surface, producing
 * refraction, chromatic dispersion, frosted blur, and specular highlights. It captures the
 * background content below the layer and renders it with optical distortion shaped by the
 * layer's geometry.
 */
class GlassStyle : public LayerStyle {
 public:
  /**
   * Creates a new GlassStyle with the specified parameters.
   * @param refraction The amount of optical distortion along curved edges, range [0, 100].
   * @param depth The inward refraction thickness from the layer edge, in layer-space pixels. The
   *              effective thickness is clamped to min(depth, minHalf, 4096), where minHalf is half
   *              of the shorter optical-shape bounding-box extent.
   * @param frost The amount of background blur (frosted glass), range [0, 100].
   * @param dispersion The intensity of chromatic aberration (rainbow prism effect), range [0, 100].
   * @param splay The blend factor for the optical normal controlling refraction and edge lighting,
   *              range [0, 100]. At 0, the normal follows the shape's edges; at 100, it points
   *              toward the shape center.
   * @param lightAngle The direction of the light source in degrees. 0 means light from directly
   *                   above, positive values rotate clockwise. Finite values are normalized to
   *                   [-180, 180].
   * @param lightIntensity The brightness of edge highlights, range [0, 100].
   */
  static std::shared_ptr<GlassStyle> Make(float refraction, float depth, float frost,
                                          float dispersion, float splay, float lightAngle,
                                          float lightIntensity);

  LayerStyleType Type() const override {
    return LayerStyleType::Glass;
  }

  /** Optical distortion strength along curved edges. Range [0, 100]. */
  float refraction() const {
    return _refraction;
  }

  /** Sets the optical distortion strength. Values outside [0, 100] are clamped; NaN becomes 0. */
  void setRefraction(float value);

  /** The configured inward refraction thickness from the layer edge, in layer-space pixels. */
  float depth() const {
    return _depth;
  }

  /**
   * Sets the inward refraction thickness in layer-space pixels. The raw value is stored unchanged;
   * rendering clamps the effective thickness to min(depth, minHalf, 4096), where minHalf is half
   * of the shorter optical-shape bounding-box extent, a bounds-derived cap rather than the
   * shortest edge-to-center distance for arbitrary paths. Infinite depth uses that bounded half
   * extent, while NaN or non-positive depth produces no refraction. Positive sub-pixel thicknesses
   * are preserved for reference parity and may produce no visible refraction on the
   * arbitrary-shape path.
   */
  void setDepth(float value);

  /** Background blur amount (frosted glass). Range [0, 100]. */
  float frost() const {
    return _frost;
  }

  /** Sets the frosted glass blur amount. Values outside [0, 100] are clamped; NaN becomes 0. */
  void setFrost(float value);

  /** Chromatic aberration intensity. Range [0, 100]. */
  float dispersion() const {
    return _dispersion;
  }

  /** Sets the chromatic aberration intensity. Values outside [0, 100] are clamped; NaN becomes 0. */
  void setDispersion(float value);

  /**
   * The blend factor for the optical normal controlling refraction and edge lighting. Range
   * [0, 100]. At 0, the normal follows the shape's edges; at 100, it points toward the shape
   * center.
   */
  float splay() const {
    return _splay;
  }

  /**
   * Sets the optical-normal blend factor controlling refraction and edge lighting. Values outside
   * [0, 100] are clamped; NaN becomes 0.
   */
  void setSplay(float value);

  /**
   * Light source direction in degrees. 0 means light from directly above, positive values
   * rotate clockwise. Finite values are normalized to [-180, 180].
   */
  float lightAngle() const {
    return _lightAngle;
  }

  /**
   * Sets the light source direction in degrees. Finite values are normalized to [-180, 180];
   * non-finite values become 0.
   */
  void setLightAngle(float degrees);

  /** Edge highlight brightness. Range [0, 100]. */
  float lightIntensity() const {
    return _lightIntensity;
  }

  /** Sets the edge highlight brightness. Values outside [0, 100] are clamped; NaN becomes 0. */
  void setLightIntensity(float value);

  LayerStylePosition position() const override {
    return LayerStylePosition::Below;
  }

  Rect filterBounds(const Rect& srcRect, float) override {
    return srcRect;
  }

  /**
   * Glass needs the background content below the layer.
   */
  uint32_t extraSourceType() const override {
    return static_cast<uint32_t>(LayerStyleExtraSourceType::Background);
  }

  /**
   * Glass covers the layer's geometry rather than its rendered content, so a layer whose
   * painting is invisible still refracts over its geometry.
   */
  LayerStyleContentSource contentSource() const override {
    return LayerStyleContentSource::Geometry;
  }

 protected:
  Rect filterBackgroundSoft(const Rect& srcRect, float contentScale) override;

  Rect filterBackgroundSharp(const Rect& srcRect, float contentScale) override;

  void onDraw(Canvas* canvas, const LayerStyleInput& input, float alpha,
              BlendMode blendMode) override;

 private:
  GlassStyle(float refraction, float depth, float frost, float dispersion, float splay,
             float lightAngle, float lightIntensity);

  std::shared_ptr<ImageFilter> getFrostFilter(float contentScale);

  void invalidateFrostFilter();

  struct BackgroundMapping;
  struct UDFSampling;

  GlassRefractionParams makeBaseRefractionParams(float halfW, float halfH,
                                                 const BackgroundMapping& mapping) const;

  std::shared_ptr<GlassRefractionImageFilter> getSDFRefractionFilter(
      GlassShapeType shapeType, float cornerRadius, float halfWidth, float halfHeight,
      const BackgroundMapping& mapping, float contentScale);

  std::shared_ptr<GlassRefractionImageFilter> getUDFRefractionFilter(
      float halfWidth, float halfHeight, const UDFSampling& udf, const BackgroundMapping& mapping,
      const GlassUDFRequest& udfRequest, float contentScale);

  float getRefractionFactor() const {
    return std::clamp(_refraction / 100.0f, 0.0f, 1.0f);
  }

  // The captured renderer maps a 100 percent dispersion setting to a 0.2 spectral fraction; the
  // dispersion loop applies this fraction to the displacement.
  float getDispersionFactor() const {
    return std::clamp(_dispersion / 100.0f, 0.0f, 1.0f) * 0.2f;
  }

  // Scales lightIntensity to [0, 1] for the shader.
  float getLightIntensityFactor() const {
    return std::clamp(_lightIntensity / 100.0f, 0.0f, 1.0f);
  }

  // The refraction thickness in layer-space pixels, clamped to half of the shorter optical shape
  // bounding-box extent (minHalf) so it matches the reference renderer's effective depth. This is
  // a bounds-derived cap, not the shortest edge-to-center distance for arbitrary paths. NaN depth
  // or non-finite minHalf yields zero, infinite depth returns the bounded half extent, and
  // non-positive depth yields zero. A caller scaling geometry must also scale depth; no scale
  // factor is applied here.
  float getGlassThickness(float minHalf) const {
    if (std::isnan(_depth) || !std::isfinite(minHalf) || _depth <= 0.0f) {
      return 0.0f;
    }
    static constexpr float MaxRefractionDepth = 4096.0f;
    auto bound = std::min(minHalf, MaxRefractionDepth);
    return bound > 0.0f ? std::min(_depth, bound) : 0.0f;
  }

  // Single physical displacement bound shared by the SDF and UDF shaders and the background-filter
  // outset. Both evaluators keep their final vector within this bound.
  float getRefractionMaxDisplacement(float minHalf) const {
    return getGlassThickness(minHalf) * getRefractionFactor();
  }

  float _refraction = 80.0f;
  float _depth = 20.0f;
  float _frost = 5.0f;
  float _dispersion = 50.0f;
  float _splay = 0.0f;
  float _lightAngle = 45.0f;
  float _lightIntensity = 80.0f;

  std::shared_ptr<ImageFilter> frostFilter = nullptr;
  float currentFrostScale = 0.0f;
};

}  // namespace tgfx
