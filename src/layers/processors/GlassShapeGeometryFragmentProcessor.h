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
  // Optical bevel width in layer pixels for the analytical SDF profile.
  float bevelSize = 1.0f;
  // When false the geometry stage skips the edge light and packs a zero light response.
  bool enableEdgeLighting = false;
};

struct GlassSDFGeometryParams : public GlassGeometryParams {
  float cornerRadius = 0.0f;
};

struct GlassUDFGeometryParams : public GlassGeometryParams {
  // Effective layer-space radius used to reconstruct edge distance from the height field.
  float smoothingRadiusLayerPixels = 0.0f;
  // Layer-space central-difference step used to estimate the height-field gradient.
  float gradientStepLayerPixels = 0.0f;
  // Size of one UDF texel in layer pixels, per axis.
  float udfPixelToLayerPixelX = 1.0f;
  float udfPixelToLayerPixelY = 1.0f;
  // Top-left position of the physical texture in the full UDF texel coordinate space.
  float textureOriginX = 0.0f;
  float textureOriginY = 0.0f;
  // Size of the UDF core frame in layer pixels. When an optical base field is used, the core is
  // centered on that shape and includes transparent padding so stroke pixels outside the base
  // shape still sample the field; the coverage fallback uses the content frame.
  float fieldWidth = 0.0f;
  float fieldHeight = 0.0f;
};

/**
 * Computes shape-dependent refraction geometry from source UV coordinates supplied in inputColor.
 * The output is vec4(refractDirection.xy, displacementDistance, lightResponse): the optical normal
 * direction, its displacement magnitude and the packed light response. The refraction processor
 * bounds the final vector to the shared physical maximum. The analytical SDF path follows the
 * captured regular-shape rim/inner bevel profile with its corner-amplified normal and face/dark
 * edge lighting over the full domain, so pixels outside the base shape collapse to the weaker
 * inner branch. The mask/UDF path evaluates the captured arbitrary-shape height-gradient model
 * with its own signed power profile and face-only edge lighting.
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
   * @param field RGBA8 texture where RGB carries the 24-bit refraction height.
   * @param params Geometry and optical parameters.
   */
  static PlacementPtr<GlassUDFGeometryFragmentProcessor> Make(BlockAllocator* allocator,
                                                              std::shared_ptr<TextureProxy> field,
                                                              const GlassUDFGeometryParams& params);

  std::string name() const override {
    return "GlassUDFGeometryFragmentProcessor";
  }

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  size_t onCountTextureSamplers() const override;

  std::shared_ptr<Texture> onTextureAt(size_t index) const override;

  SamplerState onSamplerStateAt(size_t index) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  GlassUDFGeometryFragmentProcessor(std::shared_ptr<TextureProxy> field,
                                    const GlassUDFGeometryParams& params);

  std::shared_ptr<TextureProxy> fieldProxy;
  GlassUDFGeometryParams params = {};

  friend class GLSLGlassUDFGeometryFragmentProcessor;
};

}  // namespace tgfx
