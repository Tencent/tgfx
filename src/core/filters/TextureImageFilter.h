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

struct TextureGrainDisplacementBounds {
  float minDx = 0.0f;
  float maxDx = 0.0f;
  float minDy = 0.0f;
  float maxDy = 0.0f;
};

// Internal diagnostics for the direct Bernstein source-window estimator.
struct TextureGrainEnvelopeStats {
  int rootCells = 0;            // quarter cells intersecting the drawn source rectangle
  int evaluatedCells = 0;       // root cells plus refined Bernstein node evaluations
  int splits = 0;               // 2D Bernstein subdivisions
  bool globalFallback = false;  // root budget exceeded or the coordinate domain is not refinable
};

// Non-finite or non-positive sourcePixelsPerLayerUnit is normalized to 1 by TextureImageFilter.
TextureGrainParams MakeTextureGrainParams(float sizeX, float sizeY, float radius,
                                          const Point& centerInSourcePixels, uint32_t seed = 0,
                                          float sourcePixelsPerLayerUnit = 1.0f,
                                          bool preserveInputAlpha = false);

float TextureGrainMaximumDisplacement(const TextureGrainParams& params);

// Returns a conservative displacement envelope for the gradient-noise cells covered by drawRect.
bool EstimateTextureGrainDisplacementBounds(const TextureGrainParams& params, const Rect& drawRect,
                                            const Matrix* uvMatrix,
                                            TextureGrainDisplacementBounds* bounds,
                                            TextureGrainEnvelopeStats* stats = nullptr);

bool IsTextureGrainIdentity(const TextureGrainParams& params, const Rect& sourceBounds);

bool ContainsTextureImageFilter(const std::shared_ptr<ImageFilter>& filter);

class TextureImageFilter : public ImageFilter {
 public:
  explicit TextureImageFilter(const TextureGrainParams& params);

  const TextureGrainParams& getParams() const {
    return params;
  }

 protected:
  Type type() const override {
    return Type::Texture;
  }

  Rect onFilterBounds(const Rect& rect, MapDirection mapDirection) const override;

  std::shared_ptr<TextureProxy> lockTextureProxy(std::shared_ptr<Image> source,
                                                 const Rect& renderBounds,
                                                 const TPArgs& args) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image> source,
                                                      const FPArgs& args,
                                                      const SamplingOptions& sampling,
                                                      SrcRectConstraint constraint,
                                                      const Matrix* uvMatrix) const override;

 private:
  TextureGrainParams params = {};
};

}  // namespace tgfx
