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
    PlacementPtr<FragmentProcessor> unshiftedSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly) {
  if (allocator == nullptr || displacedSource == nullptr || noise == nullptr ||
      params.preserveInputAlpha != (unshiftedSource != nullptr)) {
    return nullptr;
  }
  return allocator->make<GLSLTextureGrainFragmentProcessor>(
      std::move(displacedSource), std::move(unshiftedSource), std::move(noise), params,
      sourceAlphaOnly);
}

GLSLTextureGrainFragmentProcessor::GLSLTextureGrainFragmentProcessor(
    PlacementPtr<FragmentProcessor> displacedSource,
    PlacementPtr<FragmentProcessor> unshiftedSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly)
    : TextureGrainFragmentProcessor(std::move(displacedSource), std::move(unshiftedSource),
                                    std::move(noise), params, sourceAlphaOnly) {
}

void GLSLTextureGrainFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto radius = args.uniformHandler->addUniform("TextureGrainRadius", UniformFormat::Float,
                                                ShaderStage::Fragment);
  auto offsetX = args.uniformHandler->addUniform("TextureGrainOffsetX", UniformFormat::Float2,
                                                 ShaderStage::Fragment);
  auto offsetY = args.uniformHandler->addUniform("TextureGrainOffsetY", UniformFormat::Float2,
                                                 ShaderStage::Fragment);

  DEBUG_ASSERT(numChildProcessors() == (params.preserveInputAlpha ? 3 : 2));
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
  // The displaced and unshifted samples use separate child instances because emitting one child
  // twice would re-declare its uniforms under the same mangled names.
  std::string unshiftedColor = "textureGrainUnshifted";
  emitChild(1, &unshiftedColor, args);
  fragBuilder->codeAppendf("vec4 textureGrainClipped = %s * %s.a + %s * (1.0 - %s.a);",
                           displacedColor.c_str(), unshiftedColor.c_str(), unshiftedColor.c_str(),
                           displacedColor.c_str());
  fragBuilder->codeAppendf("textureGrainClipped.a = %s.a;", unshiftedColor.c_str());
  fragBuilder->codeAppend(
      "textureGrainClipped.rgb = "
      "min(textureGrainClipped.rgb, vec3(textureGrainClipped.a));");
  if (sourceAlphaOnly) {
    fragBuilder->codeAppendf("%s = textureGrainClipped.a * %s;", args.outputColor.c_str(),
                             args.inputColor.c_str());
  } else {
    fragBuilder->codeAppendf("%s = textureGrainClipped * %s.a;", args.outputColor.c_str(),
                             args.inputColor.c_str());
  }
}

void GLSLTextureGrainFragmentProcessor::onSetData(UniformData*,
                                                  UniformData* fragmentUniformData) const {
  auto radiusSource = params.radius * params.pixelsPerLocalUnit;
  fragmentUniformData->setData("TextureGrainRadius", radiusSource);

  auto displacedProcessor = childProcessor(0);
  DEBUG_ASSERT(displacedProcessor->numCoordTransforms() == 1);
  auto matrix = displacedProcessor->coordTransform(0)->getTotalMatrix();
  if (params.preserveInputAlpha) {
    DEBUG_ASSERT(childProcessor(1)->numCoordTransforms() == 1);
    DEBUG_ASSERT(childProcessor(1)->coordTransform(0)->getTotalMatrix() == matrix);
  }
  Point points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
  matrix.mapPoints(points, 3);
  float offsetX[2] = {points[1].x - points[0].x, points[1].y - points[0].y};
  float offsetY[2] = {points[2].x - points[0].x, points[2].y - points[0].y};
  fragmentUniformData->setData("TextureGrainOffsetX", offsetX);
  fragmentUniformData->setData("TextureGrainOffsetY", offsetY);
}

}  // namespace tgfx
