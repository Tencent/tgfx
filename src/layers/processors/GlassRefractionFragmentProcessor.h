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
#include "layers/processors/GlassShapeGeometryFragmentProcessor.h"

namespace tgfx {

struct GlassRefractionParams {
  float dispersion = 0.0f;
  float lightAngle = 0.0f;
  float lightIntensity = 0.0f;
  float origWidth = 0.0f;
  float origHeight = 0.0f;
  float maxDisplacement = 0.0f;
  float glassUVScaleX = 0.0f;
  float glassUVScaleY = 0.0f;
  float glassUVOffsetX = 0.0f;
  float glassUVOffsetY = 0.0f;
  float layerPixelToSourcePixelX = 0.0f;
  float layerPixelToSourcePixelY = 0.0f;
  float frost = 0.0f;
  GlassShapeType shapeType = GlassShapeType::AlphaMask;
};

class GlassRefractionFragmentProcessor : public FragmentProcessor {
 public:
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  friend class BlockAllocator;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;
  static PlacementPtr<GlassRefractionFragmentProcessor> Make(
      BlockAllocator* allocator, std::shared_ptr<TextureProxy> source,
      PlacementPtr<GlassShapeGeometryFragmentProcessor> geometry,
      const GlassRefractionParams& params, const Matrix& coordMatrix = Matrix::I());

  std::string name() const override {
    return "GlassRefractionFragmentProcessor";
  }

  /**
   * Returns whether the chromatic dispersion path is active: the precompiled kernel selects its
   * compile-time variant on the same predicate, so the two cannot disagree.
   */
  bool hasDispersion() const {
    return params.dispersion >= 0.01f;
  }

  size_t onCountTextureSamplers() const override;

  std::shared_ptr<Texture> onTextureAt(size_t index) const override;

  SamplerState onSamplerStateAt(size_t index) const override;

 protected:
  GlassRefractionFragmentProcessor(std::shared_ptr<TextureProxy> source,
                                   PlacementPtr<GlassShapeGeometryFragmentProcessor> geometry,
                                   const GlassRefractionParams& params, const Matrix& coordMatrix);

  std::shared_ptr<TextureProxy> sourceProxy;
  GlassRefractionParams params = {};
  CoordTransform coordTransform;
  size_t geometryIndex = 0;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, GlassOpticsP0),
                      (Float4, GlassOpticsP1),
                      (Float4, GlassOpticsP2),
                      (Float4, GlassOpticsP3))
  // clang-format on
};

}  // namespace tgfx
