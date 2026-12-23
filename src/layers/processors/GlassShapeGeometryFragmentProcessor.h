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

#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/proxies/TextureProxy.h"

namespace tgfx {

enum class GlassShapeType {
  RoundedRect,
  Ellipse,
  AlphaMask,
};

struct GlassGeometryParams {
  float halfW = 0.0f;
  float halfH = 0.0f;
  float refractionFactor = 0.0f;
  float splay = 0.0f;
  // Refraction thickness in layer pixels, already clamped to [0, min(halfW, halfH)].
  float glassThickness = 0.0f;
  // Direction of the light source in degrees, clockwise (0 = light from directly above).
  float lightAngle = 0.0f;
  /**
   * Width of the edge-light band in layer pixels; the light is drawn on the glass bevel, so this is
   * the bevel width. The shader measures the edge distance in layer pixels, so the band must be
   * widened to stay at least one screen pixel wide once the layer is scaled down; without that the
   * falloff collapses into a hard threshold. Values below one are ignored.
   */
  float edgeBandLayerPixels = 1.0f;
};

struct GlassSDFGeometryParams : public GlassGeometryParams {
  float cornerRadius = 0.0f;
  // When false the SDF stage skips the edge light and packs a zero light response.
  bool enableEdgeLighting = false;
};

struct GlassUDFGeometryParams : public GlassGeometryParams {
  // Layer-space distance used to sample the refraction field's central difference.
  float gradientSampleRadiusLayerPixels = 0.0f;
  float udfPixelToLayerPixelX = 1.0f;
  float udfPixelToLayerPixelY = 1.0f;
  /**
   * Layer-space distance between the two taps of the edge field's center difference. It must match
   * the tent radius used to build that field, otherwise the reconstructed edge distance is scaled.
   */
  float edgeSpanX = 1.0f;
  float edgeSpanY = 1.0f;
  // Top-left position of the physical texture in the full UDF texel coordinate space.
  float textureOriginX = 0.0f;
  float textureOriginY = 0.0f;
  // The edge-light field lives in a separate texture whose density is anchored to the on-screen
  // size; the sampling transform differs from the refraction field's, hence the separate origin.
  float edgeTextureOriginX = 0.0f;
  float edgeTextureOriginY = 0.0f;
  float edgePixelToLayerPixelX = 1.0f;
  float edgePixelToLayerPixelY = 1.0f;
};

/**
 * Computes shape-dependent refraction geometry from source UV coordinates supplied in inputColor.
 * The output is vec4(refractDirection.xy, displacementDistance, lightResponse): the
 * corner-amplified refraction field, its per-pixel offset and the packed light response.
 * refractDirection is unit-length whenever it is nonzero, and displacementDistance is nonnegative.
 * The refraction processor bounds the final vector to the shared physical maximum: the UDF path
 * clamps displacementDistance, while the SDF path retains its component-wise vector clamp. The
 * analytical SDF path carries the two edge terms (light-facing edge and light-away back-side rim,
 * coefficients 1 and 0.6), shading the adjacent edge faces separately and blending their responses
 * around a corner, plus a signed wide-band dark term (coefficient 0.05) on the light-facing side,
 * whose ramp is clamp(1 - edgeDistance / glassThickness, 0, 1)^2 read straight from the physical
 * glass thickness.
 * The mask/UDF path keeps the two edge terms only. Its tent-generated transition band is
 * approximately 0.6 * glassThickness wide and it has no wide-band dark term, so its profile is not
 * an SDF or Figma equivalent; profile alignment is outside this depth-unit change.
 */
class GlassShapeGeometryFragmentProcessor : public FragmentProcessor {
 protected:
  explicit GlassShapeGeometryFragmentProcessor(uint32_t classID) : FragmentProcessor(classID) {
  }
};

class GlassSDFGeometryFragmentProcessor : public GlassShapeGeometryFragmentProcessor {
 public:
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  friend class BlockAllocator;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;
  static PlacementPtr<GlassSDFGeometryFragmentProcessor> Make(BlockAllocator* allocator,
                                                              GlassShapeType shapeType,
                                                              const GlassSDFGeometryParams& params);

  std::string name() const override {
    return "GlassSDFGeometryFragmentProcessor";
  }

  GlassShapeType getShapeType() const {
    return shapeType;
  }

  const GlassSDFGeometryParams& getParams() const {
    return params;
  }

 protected:
  GlassSDFGeometryFragmentProcessor(GlassShapeType shapeType, const GlassSDFGeometryParams& params);

  GlassShapeType shapeType = GlassShapeType::RoundedRect;
  GlassSDFGeometryParams params = {};

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, GlassShapeP0),
                      (Float4, GlassShapeP1))
  TGFX_UNIFORM_STRUCT(FLightParameters, (Float2, GlassLightDir))
  // clang-format on
};

class GlassUDFGeometryFragmentProcessor : public GlassShapeGeometryFragmentProcessor {
 public:
  DEFINE_PROCESSOR_CLASS_ID
  friend class BlockAllocator;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;
  /**
   * @description Creates the processor.
   * @param mask RGBA8 texture where RGB carries the 24-bit refraction height.
   * @param edgeMask RGBA8 texture whose A carries the edge light height; only required when
   * enableEdgeLighting is true.
   */
  static PlacementPtr<GlassUDFGeometryFragmentProcessor> Make(
      BlockAllocator* allocator, std::shared_ptr<TextureProxy> mask,
      std::shared_ptr<TextureProxy> edgeMask, const GlassUDFGeometryParams& params,
      bool enableEdgeLighting);

  std::string name() const override {
    return "GlassUDFGeometryFragmentProcessor";
  }

  bool isEdgeLightingEnabled() const {
    return enableEdgeLighting;
  }

  const GlassUDFGeometryParams& getParams() const {
    return params;
  }

  const std::shared_ptr<TextureProxy>& getMaskProxy() const {
    return maskProxy;
  }

  const std::shared_ptr<TextureProxy>& getEdgeMaskProxy() const {
    return edgeMaskProxy;
  }

  std::shared_ptr<Texture> onTextureAt(size_t index) const override;

  SamplerState onSamplerStateAt(size_t index) const override;

  size_t onCountTextureSamplers() const override;

 protected:
  GlassUDFGeometryFragmentProcessor(std::shared_ptr<TextureProxy> mask,
                                    std::shared_ptr<TextureProxy> edgeMask,
                                    const GlassUDFGeometryParams& params, bool enableEdgeLighting);

  std::shared_ptr<TextureProxy> maskProxy;
  std::shared_ptr<TextureProxy> edgeMaskProxy;
  GlassUDFGeometryParams params = {};
  bool enableEdgeLighting = false;

 public:
  Value<Float4> emitCode(ShaderCtx& ctx) const override;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, GlassShapeP0),
                      (Float4, GlassShapeP1),
                      (Float4, GlassFineMaskUV),
                      (Float1, GlassGradientRadius))
  TGFX_UNIFORM_STRUCT(FLightParameters,
                      (Float2, GlassEdgeSpan),
                      (Float4, GlassEdgeMaskUV),
                      (Float2, GlassLightDir))
  // clang-format on
};

}  // namespace tgfx
