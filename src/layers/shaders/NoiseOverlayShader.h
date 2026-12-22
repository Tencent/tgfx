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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "core/shaders/CustomShader.h"
#include "tgfx/core/Color.h"

namespace tgfx {

enum class NoiseOverlayMode {
  Mono,
  Duo,
  Multi,
};

struct NoiseOverlayParams {
  NoiseOverlayMode mode = NoiseOverlayMode::Mono;
  float darkLowerThreshold = 0.0f;
  float darkUpperThreshold = 0.0f;
  float brightLowerThreshold = 0.0f;
  float brightUpperThreshold = 0.0f;
  float opacity = 1.0f;

  bool operator==(const NoiseOverlayParams& other) const {
    return mode == other.mode && darkLowerThreshold == other.darkLowerThreshold &&
           darkUpperThreshold == other.darkUpperThreshold &&
           brightLowerThreshold == other.brightLowerThreshold &&
           brightUpperThreshold == other.brightUpperThreshold && opacity == other.opacity;
  }
};

/**
 * Internal shader used by NoiseFilter to apply the density, color, and alpha handling for Mono,
 * Duo, and Multi noise overlays from a single noise shader evaluation. NoiseStyle keeps its existing
 * shader graph and shares the underlying noise, density, and matrix helpers.
 */
class NoiseOverlayShader : public CustomShader {
 public:
  DEFINE_CUSTOM_SHADER_CLASS_ID

  static std::shared_ptr<Shader> Make(float size, float scale, float seed,
                                      const NoiseOverlayParams& params, const Color& firstColor,
                                      const Color& secondColor = Color::Transparent());

 protected:
  bool isEqual(const Shader* shader) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(
      const FPArgs& args, const Matrix* uvMatrix,
      const std::shared_ptr<ColorSpace>& dstColorSpace) const override;

 private:
  NoiseOverlayShader(std::shared_ptr<Shader> noiseShader, float noiseSize, float noiseScale,
                     float noiseSeed, const NoiseOverlayParams& params, const Color& firstColor,
                     const Color& secondColor);

  std::shared_ptr<Shader> noiseShader = nullptr;
  float noiseSize = 0.0f;
  float noiseScale = 1.0f;
  float noiseSeed = 0.0f;
  NoiseOverlayParams params = {};
  Color firstColor = Color::Transparent();
  Color secondColor = Color::Transparent();
};

}  // namespace tgfx
