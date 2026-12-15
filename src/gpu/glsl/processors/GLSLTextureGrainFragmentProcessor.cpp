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

#include "GLSLTextureGrainFragmentProcessor.h"
#include <string>

namespace tgfx {

PlacementPtr<TextureGrainFragmentProcessor> TextureGrainFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> displacedSource,
    PlacementPtr<FragmentProcessor> unshiftedSource,
    PlacementPtr<FragmentProcessor> attenuatedSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly) {
  if (allocator == nullptr || displacedSource == nullptr || noise == nullptr ||
      params.preserveInputAlpha != (unshiftedSource != nullptr) ||
      params.preserveInputAlpha != (attenuatedSource != nullptr)) {
    return nullptr;
  }
  return allocator->make<GLSLTextureGrainFragmentProcessor>(
      std::move(displacedSource), std::move(unshiftedSource), std::move(attenuatedSource),
      std::move(noise), params, sourceAlphaOnly);
}

GLSLTextureGrainFragmentProcessor::GLSLTextureGrainFragmentProcessor(
    PlacementPtr<FragmentProcessor> displacedSource,
    PlacementPtr<FragmentProcessor> unshiftedSource,
    PlacementPtr<FragmentProcessor> attenuatedSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly)
    : TextureGrainFragmentProcessor(std::move(displacedSource), std::move(unshiftedSource),
                                    std::move(attenuatedSource), std::move(noise), params,
                                    sourceAlphaOnly) {
}

void GLSLTextureGrainFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto radius = args.uniformHandler->addUniform("TextureGrainRadius", UniformFormat::Float,
                                                ShaderStage::Fragment);
  auto offsetX = args.uniformHandler->addUniform("TextureGrainOffsetX", UniformFormat::Float2,
                                                 ShaderStage::Fragment);
  auto offsetY = args.uniformHandler->addUniform("TextureGrainOffsetY", UniformFormat::Float2,
                                                 ShaderStage::Fragment);

  DEBUG_ASSERT(numChildProcessors() == (params.preserveInputAlpha ? 4 : 2));
  auto noiseIndex = numChildProcessors() - 1;
  std::string noiseColor = "textureGrainNoise";
  emitChild(noiseIndex, &noiseColor, args);
  fragBuilder->codeAppendf("highp vec2 textureGrainOffset = %s * %s.rg;", radius.c_str(),
                           noiseColor.c_str());
  fragBuilder->codeAppendf(
      "highp vec2 textureGrainChildOffset = "
      "textureGrainOffset.x * %s + textureGrainOffset.y * %s;",
      offsetX.c_str(), offsetY.c_str());
  auto offsetCoord = [](std::string_view coord) {
    return "(" + std::string(coord) + " + textureGrainChildOffset)";
  };

  std::string displacedColor = "textureGrainDisplaced";
  emitChild(0, &displacedColor, args, offsetCoord);
  if (!params.preserveInputAlpha) {
    if (sourceAlphaOnly) {
      fragBuilder->codeAppendf("%s = %s.a * %s;", args.outputColor.c_str(), displacedColor.c_str(),
                               args.inputColor.c_str());
    } else {
      fragBuilder->codeAppendf("%s = %s * %s.a;", args.outputColor.c_str(), displacedColor.c_str(),
                               args.inputColor.c_str());
    }
    return;
  }

  // Keep this path single-exit: Vulkan needs the downstream xfer stage to write transparent
  // fragments instead of returning from main with an undefined fragment output.
  // The first displaced, unshifted, and attenuated samples use separate child instances because
  // emitting one child twice would re-declare its uniforms under the same mangled names.
  std::string unshiftedColor = "textureGrainUnshifted";
  emitChild(1, &unshiftedColor, args);
  fragBuilder->codeAppendf(
      "float textureGrainAlphaFactor = "
      "pow(%s.a, 0.2) * pow(%s.a, 0.2);",
      unshiftedColor.c_str(), displacedColor.c_str());
  auto attenuatedOffsetCoord = [](std::string_view coord) {
    return "(" + std::string(coord) + " + textureGrainChildOffset * textureGrainAlphaFactor)";
  };
  std::string attenuatedColor = "textureGrainAttenuated";
  emitChild(2, &attenuatedColor, args, attenuatedOffsetCoord);
  // Preserve the unshifted alpha while smoothly converging the color to the original sample when
  // the attenuated displacement becomes transparent.
  fragBuilder->codeAppendf(
      "float textureGrainOriginalAlpha = max(%s.a, 0.000001);"
      "float textureGrainVisibility = "
      "smoothstep(0.0, textureGrainOriginalAlpha, %s.a);"
      "vec3 textureGrainOriginalColor = %s.rgb / textureGrainOriginalAlpha;"
      "vec3 textureGrainAttenuatedColor = %s.rgb / max(%s.a, 0.000001);"
      "vec3 textureGrainFinalColor = "
      "mix(textureGrainOriginalColor, textureGrainAttenuatedColor, textureGrainVisibility);"
      "vec3 textureGrainFinalPremul = min(textureGrainFinalColor * %s.a, vec3(%s.a));"
      "vec4 textureGrainFinal = vec4(textureGrainFinalPremul, %s.a);",
      unshiftedColor.c_str(), attenuatedColor.c_str(), unshiftedColor.c_str(),
      attenuatedColor.c_str(), attenuatedColor.c_str(), unshiftedColor.c_str(),
      unshiftedColor.c_str(), unshiftedColor.c_str());
  if (sourceAlphaOnly) {
    fragBuilder->codeAppendf("%s = textureGrainFinal.a * %s;", args.outputColor.c_str(),
                             args.inputColor.c_str());
  } else {
    fragBuilder->codeAppendf("%s = textureGrainFinal * %s.a;", args.outputColor.c_str(),
                             args.inputColor.c_str());
  }
}

void GLSLTextureGrainFragmentProcessor::onSetData(UniformData*,
                                                  UniformData* fragmentUniformData) const {
  auto radiusSource = params.radius * params.sourcePixelsPerLayerUnit;
  fragmentUniformData->setData("TextureGrainRadius", radiusSource);
  auto displacedProcessor = childProcessor(0);
  auto noiseProcessor = childProcessor(numChildProcessors() - 1);
  DEBUG_ASSERT(displacedProcessor->numCoordTransforms() == 1 &&
               noiseProcessor->numCoordTransforms() == 1);
  TextureGrainOffsetBasis offsetBasis = {};
  [[maybe_unused]] auto validBasis =
      ComputeOffsetBasis(displacedProcessor->coordTransform(0)->getTotalMatrix(),
                         noiseProcessor->coordTransform(0)->getTotalMatrix(), &offsetBasis);
  DEBUG_ASSERT(validBasis);
  float offsetX[2] = {offsetBasis.x.x, offsetBasis.x.y};
  float offsetY[2] = {offsetBasis.y.x, offsetBasis.y.y};
  fragmentUniformData->setData("TextureGrainOffsetX", offsetX);
  fragmentUniformData->setData("TextureGrainOffsetY", offsetY);
}

}  // namespace tgfx
