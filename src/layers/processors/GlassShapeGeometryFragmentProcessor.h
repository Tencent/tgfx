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
  // while the fields and analytical shapes use the exact vector bounds; zero values fall back to
  // the exact bounds.
  float frameWidth = 0.0f;
  float frameHeight = 0.0f;
  float frameShiftX = 0.0f;
  float frameShiftY = 0.0f;
  float refractionFactor = 0.0f;
  float splay = 0.0f;
  float glassThickness = 0.0f;
  // Direction of the light source in degrees, clockwise (0 = light from directly above).
  float lightAngle = 0.0f;
};

struct GlassSDFGeometryParams : public GlassGeometryParams {
  float cornerRadius = 0.0f;
  // Optical bevel in layer pixels, independent of the screen-space highlight floor.
  float bevelSize = 1.0f;
  // When false the SDF stage skips the edge light and packs a zero light response.
  bool enableEdgeLighting = false;
};

struct GlassHeightFieldGeometryParams : public GlassGeometryParams {
  // When false the height-field stage skips the face-light response and packs zero light.
  bool enableEdgeLighting = false;
  float fieldPixelToLayerPixelX = 1.0f;
  float fieldPixelToLayerPixelY = 1.0f;
  // The generated textures are windows of the full-layer field grid. All six values are in field
  // texels and must be updated together.
  float fullWidth = 0.0f;
  float fullHeight = 0.0f;
  float textureOriginX = 0.0f;
  float textureOriginY = 0.0f;
  float textureWidth = 0.0f;
  float textureHeight = 0.0f;

  float bevelFullWidth = 0.0f;
  float bevelFullHeight = 0.0f;
  float bevelTextureOriginX = 0.0f;
  float bevelTextureOriginY = 0.0f;
  float bevelTextureWidth = 0.0f;
  float bevelTextureHeight = 0.0f;
};

/**
 * Computes shape-dependent refraction geometry from source UV coordinates supplied in inputColor.
 * The output is vec4(refractDirection.xy, displacementDistance, lightResponse). The analytical SDF
 * evaluator uses the captured SDF profile with a one-layer-pixel optical bevel. The arbitrary
 * evaluator uses the captured consumption formula with an engineering-generated coverage height
 * map, preserving its gradient magnitude in the optical vector.
 *
 * Recognized regular shapes use the analytical SDF. Arbitrary masks use blurred coverage for the
 * optical height; a distance field supplies only the separate bevel ramp.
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

class GlassHeightFieldGeometryFragmentProcessor : public GlassShapeGeometryFragmentProcessor {
 public:
  /**
   * @description Creates the processor.
   * @param heightField RGBA8 texture where RGB carries a 24-bit soft coverage height.
   * @param bevelField RGBA8 texture where alpha carries the normalized signed boundary distance.
   */
  static PlacementPtr<GlassHeightFieldGeometryFragmentProcessor> Make(
      BlockAllocator* allocator, std::shared_ptr<TextureProxy> heightField,
      std::shared_ptr<TextureProxy> bevelField, const GlassHeightFieldGeometryParams& params);

  std::string name() const override {
    return "GlassHeightFieldGeometryFragmentProcessor";
  }

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  size_t onCountTextureSamplers() const override;

  std::shared_ptr<Texture> onTextureAt(size_t index) const override;

  SamplerState onSamplerStateAt(size_t index) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  GlassHeightFieldGeometryFragmentProcessor(std::shared_ptr<TextureProxy> heightField,
                                            std::shared_ptr<TextureProxy> bevelField,
                                            const GlassHeightFieldGeometryParams& params);

  std::shared_ptr<TextureProxy> heightFieldProxy;
  std::shared_ptr<TextureProxy> bevelFieldProxy;
  GlassHeightFieldGeometryParams params = {};

  friend class GLSLGlassHeightFieldGeometryFragmentProcessor;
};

}  // namespace tgfx
