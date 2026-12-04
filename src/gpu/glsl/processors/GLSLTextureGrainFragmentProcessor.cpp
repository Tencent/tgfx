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

namespace tgfx {

PlacementPtr<TextureGrainFragmentProcessor> TextureGrainFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> source,
    PlacementPtr<FragmentProcessor> originalSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly) {
  if (allocator == nullptr || source == nullptr || noise == nullptr ||
      params.preserveInputAlpha != (originalSource != nullptr)) {
    return nullptr;
  }
  return allocator->make<GLSLTextureGrainFragmentProcessor>(
      std::move(source), std::move(originalSource), std::move(noise), params, sourceAlphaOnly);
}

GLSLTextureGrainFragmentProcessor::GLSLTextureGrainFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, PlacementPtr<FragmentProcessor> originalSource,
    PlacementPtr<FragmentProcessor> noise, const TextureGrainParams& params, bool sourceAlphaOnly)
    : TextureGrainFragmentProcessor(std::move(source), std::move(originalSource), std::move(noise),
                                    params, sourceAlphaOnly) {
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
  fragBuilder->codeAppendf("highp vec2 grainNoise = %s.rg / max(%s.a, 9.9999997473787516e-05);",
                           noiseColor.c_str(), noiseColor.c_str());
  fragBuilder->codeAppendf("highp vec2 grainOffset = %s * (grainNoise * 2.0 - 1.0);",
                           radius.c_str());
  fragBuilder->codeAppendf("highp vec2 childOffset = grainOffset.x * %s + grainOffset.y * %s;",
                           offsetX.c_str(), offsetY.c_str());
  auto offsetCoord = [](std::string_view coord) {
    return "(" + std::string(coord) + " + childOffset)";
  };

  if (!params.preserveInputAlpha) {
    std::string displacedColor = "textureGrainDisplaced";
    emitChild(0, &displacedColor, args, offsetCoord);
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
  // The original and displaced samples use separate child instances because emitting one child
  // twice would re-declare its uniforms under the same mangled names.
  std::string originalColor = "textureGrainOriginal";
  emitChild(0, &originalColor, args);
  std::string displacedColor = "textureGrainDisplaced";
  emitChild(1, &displacedColor, args, offsetCoord);
  fragBuilder->codeAppendf("vec4 textureGrainClipped = %s * %s.a + %s * (1.0 - %s.a);",
                           displacedColor.c_str(), originalColor.c_str(), originalColor.c_str(),
                           displacedColor.c_str());
  fragBuilder->codeAppendf("textureGrainClipped.a = %s.a;", originalColor.c_str());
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
  // Radius is in layer-local units. The child transform below converts it to source-image pixels.
  fragmentUniformData->setData("TextureGrainRadius", params.radius);

  auto sourceProcessor = childProcessor(0);
  DEBUG_ASSERT(sourceProcessor->numCoordTransforms() == 1);
  auto matrix = sourceProcessor->coordTransform(0)->getTotalMatrix();
  Point points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
  matrix.mapPoints(points, 3);
  float offsetX[2] = {points[1].x - points[0].x, points[1].y - points[0].y};
  float offsetY[2] = {points[2].x - points[0].x, points[2].y - points[0].y};
  fragmentUniformData->setData("TextureGrainOffsetX", offsetX);
  fragmentUniformData->setData("TextureGrainOffsetY", offsetY);
}

}  // namespace tgfx
