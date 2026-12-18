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
  // Size of the sampled content frame in layer pixels and the offset of its center from the exact
  // shape-bounds center. The background image is sampled over the rounded tight content frame,
  // while the analytical shapes use the exact vector bounds; zero values fall back to the exact
  // bounds.
  float frameWidth = 0.0f;
  float frameHeight = 0.0f;
  float frameShiftX = 0.0f;
  float frameShiftY = 0.0f;
  float refractionFactor = 0.0f;
  float splay = 0.0f;
  float glassThickness = 0.0f;
  // Direction of the light source in degrees, clockwise (0 = light from directly above).
  float lightAngle = 0.0f;
  /**
   * Width of the edge-light band in layer pixels for the mask/UDF path; the light is drawn on the
   * glass bevel, so this is the bevel width. The shader measures the edge distance in layer pixels,
   * so the band must be widened to stay at least one screen pixel wide once the layer is scaled
   * down; without that the falloff collapses into a hard threshold. Values below one are ignored.
   */
  float edgeBandLayerPixels = 1.0f;
};

struct GlassSDFGeometryParams : public GlassGeometryParams {
  float cornerRadius = 0.0f;
  // Optical bevel in layer pixels, independent of the screen-space highlight floor.
  float bevelSize = 1.0f;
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
 * The output is vec4(refractDirection.xy, displacementDistance, lightResponse): the refraction
 * field, its per-pixel offset and the packed light response. refractDirection is unit-length
 * whenever it is nonzero, and displacementDistance is nonnegative. The refraction processor bounds
 * the final vector to the shared physical maximum. The analytical SDF evaluator uses an analytic
 * tent coverage gradient with a one-layer-pixel optical bevel and the shared rim/inner displacement
 * and edge-lighting model. The mask/UDF path keeps its existing generated-field profile.
 */
class GlassShapeGeometryFragmentProcessor : public FragmentProcessor {
 protected:
  explicit GlassShapeGeometryFragmentProcessor(uint32_t classID) : FragmentProcessor(classID) {
  }
};

class GlassSDFGeometryFragmentProcessor : public GlassShapeGeometryFragmentProcessor {
 public:
  static PlacementPtr<GlassSDFGeometryFragmentProcessor> Make(BlockAllocator* allocator,
                                                              GlassShapeType shapeType,
                                                              const GlassSDFGeometryParams& params);

  std::string name() const override {
    return "GlassSDFGeometryFragmentProcessor";
  }

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  GlassSDFGeometryFragmentProcessor(GlassShapeType shapeType, const GlassSDFGeometryParams& params);

  GlassShapeType shapeType = GlassShapeType::RoundedRect;
  GlassSDFGeometryParams params = {};

  friend class GLSLGlassSDFGeometryFragmentProcessor;
};

class GlassUDFGeometryFragmentProcessor : public GlassShapeGeometryFragmentProcessor {
 public:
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

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  size_t onCountTextureSamplers() const override;

  std::shared_ptr<Texture> onTextureAt(size_t index) const override;

  SamplerState onSamplerStateAt(size_t index) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  GlassUDFGeometryFragmentProcessor(std::shared_ptr<TextureProxy> mask,
                                    std::shared_ptr<TextureProxy> edgeMask,
                                    const GlassUDFGeometryParams& params, bool enableEdgeLighting);

  std::shared_ptr<TextureProxy> maskProxy;
  std::shared_ptr<TextureProxy> edgeMaskProxy;
  GlassUDFGeometryParams params = {};
  bool enableEdgeLighting = false;

  friend class GLSLGlassUDFGeometryFragmentProcessor;
};

}  // namespace tgfx
