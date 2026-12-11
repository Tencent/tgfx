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

#pragma once

#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

// Procedural frequency and radius use layer-local units. The center is expressed in source-image
// pixels so all sampling paths share one explicit coordinate contract.
struct TextureGrainParams {
  float frequencyX = 0.04f;
  float frequencyY = 0.04f;
  float radius = 8.0f;
  uint32_t seed = 0;
  Point centerInSourcePixels = Point::Zero();
  float sourcePixelsPerLayerUnit = 1.0f;
  bool preserveInputAlpha = false;
};

// Internal rasterization policy for the expanded source used by TextureImageFilter. A zero scale
// selects fallback sizing derived from the complete source bounds.
struct TextureSourceRasterPolicy {
  // Reciprocal power-of-two source raster density. The grid origin is fixed at source (0, 0).
  float scale = 0.0f;
};

// Non-finite or non-positive sourcePixelsPerLayerUnit is normalized to 1 by TextureImageFilter.
TextureGrainParams MakeTextureGrainParams(float sizeX, float sizeY, float radius,
                                          const Point& centerInSourcePixels, uint32_t seed = 0,
                                          float sourcePixelsPerLayerUnit = 1.0f,
                                          bool preserveInputAlpha = false);

float TextureGrainMaximumDisplacement(const TextureGrainParams& params);

bool IsTextureGrainIdentity(const TextureGrainParams& params, const Rect& sourceBounds);

bool ContainsTextureImageFilter(const std::shared_ptr<ImageFilter>& filter);

// Returns a bounded reciprocal power-of-two raster scale for a source range already expressed in
// display pixels.
TextureSourceRasterPolicy MakeTextureSourceRasterPolicy(double sourceRange);

class TextureImageFilter : public ImageFilter {
 public:
  explicit TextureImageFilter(const TextureGrainParams& params,
                              const TextureSourceRasterPolicy& sourceRasterPolicy = {});

  const TextureGrainParams& getParams() const {
    return params;
  }

 protected:
  Type type() const override {
    return Type::Texture;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection mapDirection) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image> source,
                                                      const FPArgs& args,
                                                      const SamplingOptions& sampling,
                                                      SrcRectConstraint constraint,
                                                      const Matrix* uvMatrix) const override;

 private:
  TextureGrainParams params = {};
  TextureSourceRasterPolicy sourceRasterPolicy = {};
};

}  // namespace tgfx
