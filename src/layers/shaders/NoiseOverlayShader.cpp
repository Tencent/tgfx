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

#include "layers/shaders/NoiseOverlayShader.h"
#include "core/utils/ColorHelper.h"
#include "core/utils/Types.h"
#include "gpu/processors/FragmentProcessor.h"
#include "layers/NoiseDensityUtils.h"
#include "layers/processors/NoiseOverlayFragmentProcessor.h"

namespace tgfx {

std::shared_ptr<Shader> NoiseOverlayShader::Make(float size, float scale, float seed,
                                                 const NoiseOverlayParams& params,
                                                 const Color& firstColor,
                                                 const Color& secondColor) {
  auto noiseShader = MakeNoiseShader(size, scale, seed);
  if (noiseShader == nullptr) {
    return nullptr;
  }
  auto shader = std::shared_ptr<NoiseOverlayShader>(new NoiseOverlayShader(
      std::move(noiseShader), size, scale, seed, params, firstColor, secondColor));
  shader->weakThis = shader;
  return shader;
}

NoiseOverlayShader::NoiseOverlayShader(std::shared_ptr<Shader> noiseShader, float noiseSize,
                                       float noiseScale, float noiseSeed,
                                       const NoiseOverlayParams& params, const Color& firstColor,
                                       const Color& secondColor)
    : CustomShader(ClassID()), noiseShader(std::move(noiseShader)), noiseSize(noiseSize),
      noiseScale(noiseScale), noiseSeed(noiseSeed), params(params), firstColor(firstColor),
      secondColor(secondColor) {
}

bool NoiseOverlayShader::isEqual(const Shader* shader) const {
  if (Types::Get(shader) != Type::Custom) {
    return false;
  }
  const auto* customShader = static_cast<const CustomShader*>(shader);
  if (customShader->classID() != ClassID()) {
    return false;
  }
  const auto* other = static_cast<const NoiseOverlayShader*>(customShader);
  return noiseSize == other->noiseSize && noiseScale == other->noiseScale &&
         noiseSeed == other->noiseSeed && params == other->params &&
         firstColor == other->firstColor && secondColor == other->secondColor;
}

PlacementPtr<FragmentProcessor> NoiseOverlayShader::asFragmentProcessor(
    const FPArgs& args, const Matrix* uvMatrix,
    const std::shared_ptr<ColorSpace>& dstColorSpace) const {
  if (args.context == nullptr) {
    return nullptr;
  }
  auto noiseProcessor = FragmentProcessor::Make(noiseShader, args, uvMatrix, dstColorSpace);
  if (noiseProcessor == nullptr) {
    return nullptr;
  }
  auto first = ToPMColor(firstColor, dstColorSpace);
  auto second = ToPMColor(secondColor, dstColorSpace);
  return NoiseOverlayFragmentProcessor::Make(args.context->drawingAllocator(),
                                             std::move(noiseProcessor), params, first, second);
}

}  // namespace tgfx
