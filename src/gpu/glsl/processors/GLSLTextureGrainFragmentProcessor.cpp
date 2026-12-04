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
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include "core/utils/TextureGrainNoise.h"

namespace tgfx {

namespace {

std::string FloatLiteral(float value) {
  std::ostringstream stream;
  stream.imbue(std::locale::classic());
  stream << std::setprecision(std::numeric_limits<float>::max_digits10) << value;
  auto result = stream.str();
  if (result.find_first_of(".eE") == std::string::npos) {
    result += ".0";
  }
  return result;
}

void AppendNoiseFunctions(FragmentShaderBuilder* fragBuilder, SamplerHandle gradientSampler,
                          const std::string& gradientName, const std::string& noiseName,
                          const std::string& fbmName) {
  static_assert(TextureGrainOctaveCount == 3);
  auto tableSize = std::to_string(TextureGrainTableSize);
  auto tableSizeFloat = tableSize + ".0";
  auto lookup = fragBuilder->getTextureLookupExpression(
      gradientSampler, "(wrapped + vec2(0.5)) / " + tableSizeFloat);
  std::string fbmExpression;
  float weight = 1.0f;
  float scale = 1.0f;
  for (int octave = 0; octave < TextureGrainOctaveCount; ++octave) {
    if (!fbmExpression.empty()) {
      fbmExpression += " + ";
    }
    fbmExpression += FloatLiteral(weight) + " * " + noiseName + "(position";
    if (octave > 0) {
      fbmExpression += " * " + FloatLiteral(scale);
    }
    fbmExpression += ", offset" + std::to_string(octave) + ")";
    weight *= TextureGrainPersistence;
    scale *= TextureGrainOctaveScale;
  }
  fragBuilder->addFunction(
      "highp vec4 " + gradientName +
      "(highp vec2 cell) {\n"
      "  highp vec2 wrapped = mod(cell, " +
      tableSizeFloat +
      ");\n"
      "  return " +
      lookup +
      " * 2.0 - 1.0;\n"
      "}\n\n"
      "highp vec2 " +
      noiseName +
      "(highp vec2 position, highp vec2 tableOffset) {\n"
      "  highp vec2 base = floor(position);\n"
      "  highp vec2 fraction = fract(position);\n"
      "  highp vec2 smoothValue = fraction * fraction * (3.0 - 2.0 * fraction);\n"
      "  highp vec4 g00 = " +
      gradientName +
      "(base + tableOffset);\n"
      "  highp vec4 g10 = " +
      gradientName +
      "(base + tableOffset + vec2(1.0, 0.0));\n"
      "  highp vec4 g01 = " +
      gradientName +
      "(base + tableOffset + vec2(0.0, 1.0));\n"
      "  highp vec4 g11 = " +
      gradientName +
      "(base + tableOffset + vec2(1.0, 1.0));\n"
      "  highp vec2 offsetX = fraction - vec2(1.0, 0.0);\n"
      "  highp vec2 offsetY = fraction - vec2(0.0, 1.0);\n"
      "  highp vec2 offsetXY = fraction - vec2(1.0, 1.0);\n"
      "  highp vec2 bottomLeft = vec2(dot(g00.rg, fraction), "
      "dot(g00.ba, fraction));\n"
      "  highp vec2 bottomRight = vec2(dot(g10.rg, offsetX), dot(g10.ba, "
      "offsetX));\n"
      "  highp vec2 topLeft = vec2(dot(g01.rg, offsetY), dot(g01.ba, "
      "offsetY));\n"
      "  highp vec2 topRight = vec2(dot(g11.rg, offsetXY), dot(g11.ba, "
      "offsetXY));\n"
      "  highp vec2 bottom = mix(bottomLeft, bottomRight, smoothValue.x);\n"
      "  highp vec2 top = mix(topLeft, topRight, smoothValue.x);\n"
      "  return mix(bottom, top, smoothValue.y);\n"
      "}\n\n"
      "highp vec2 " +
      fbmName +
      "(highp vec2 position, highp vec2 offset0, highp vec2 offset1, "
      "highp vec2 offset2) {\n"
      "  return " +
      fbmExpression +
      ";\n"
      "}\n");
}

}  // namespace

PlacementPtr<TextureGrainFragmentProcessor> TextureGrainFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> source,
    PlacementPtr<FragmentProcessor> originalSource, std::shared_ptr<TextureView> gradientView,
    const TextureGrainParams& params, bool sourceAlphaOnly, const Matrix& coordMatrix) {
  if (allocator == nullptr || source == nullptr || gradientView == nullptr ||
      params.preserveInputAlpha != (originalSource != nullptr)) {
    return nullptr;
  }
  return allocator->make<GLSLTextureGrainFragmentProcessor>(
      std::move(source), std::move(originalSource), std::move(gradientView), params,
      sourceAlphaOnly, coordMatrix);
}

GLSLTextureGrainFragmentProcessor::GLSLTextureGrainFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, PlacementPtr<FragmentProcessor> originalSource,
    std::shared_ptr<TextureView> gradientView, const TextureGrainParams& params,
    bool sourceAlphaOnly, const Matrix& coordMatrix)
    : TextureGrainFragmentProcessor(std::move(source), std::move(originalSource),
                                    std::move(gradientView), params, sourceAlphaOnly, coordMatrix) {
}

void GLSLTextureGrainFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto common = args.uniformHandler->addUniform("TextureGrainCommon", UniformFormat::Float4,
                                                ShaderStage::Fragment);
  auto geometry = args.uniformHandler->addUniform("TextureGrainGeometry", UniformFormat::Float2,
                                                  ShaderStage::Fragment);
  auto pixelsPerLocalUnit = args.uniformHandler->addUniform(
      "TextureGrainPixelsPerLocalUnit", UniformFormat::Float, ShaderStage::Fragment);
  auto offsets01 = args.uniformHandler->addUniform("TextureGrainOffsets01", UniformFormat::Float4,
                                                   ShaderStage::Fragment);
  auto offsets2 = args.uniformHandler->addUniform("TextureGrainOffsets2", UniformFormat::Float4,
                                                  ShaderStage::Fragment);
  auto offsetX = args.uniformHandler->addUniform("TextureGrainOffsetX", UniformFormat::Float2,
                                                 ShaderStage::Fragment);
  auto offsetY = args.uniformHandler->addUniform("TextureGrainOffsetY", UniformFormat::Float2,
                                                 ShaderStage::Fragment);

  DEBUG_ASSERT(numChildProcessors() == (params.preserveInputAlpha ? 2 : 1));
  auto gradientName = fragBuilder->getMangledFunctionName("textureGrainGradient");
  auto noiseName = fragBuilder->getMangledFunctionName("textureGrainNoise");
  auto fbmName = fragBuilder->getMangledFunctionName("textureGrainFBM");
  auto gradientSampler = (*args.textureSamplers)[0];
  AppendNoiseFunctions(fragBuilder, gradientSampler, gradientName, noiseName, fbmName);

  auto appendGrainOffset = [&](const std::string& sourcePoint) {
    fragBuilder->codeAppendf("highp vec2 textureGrainLocalPoint = %s / %s;", sourcePoint.c_str(),
                             pixelsPerLocalUnit.c_str());
    fragBuilder->codeAppendf(
        "highp vec2 textureGrainPoint = (textureGrainLocalPoint - %s) * %s.xy;", geometry.c_str(),
        common.c_str());
    fragBuilder->codeAppendf(
        "highp vec2 textureGrainNoiseValue = %s(textureGrainPoint, %s.xy, %s.zw, %s.xy);",
        fbmName.c_str(), offsets01.c_str(), offsets01.c_str(), offsets2.c_str());
    fragBuilder->codeAppendf("highp vec2 textureGrainOffset = %s.z * textureGrainNoiseValue;",
                             common.c_str());
    fragBuilder->codeAppendf(
        "highp vec2 textureGrainChildOffset = "
        "textureGrainOffset.x * %s + textureGrainOffset.y * %s;",
        offsetX.c_str(), offsetY.c_str());
  };

  auto sourcePoint = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  appendGrainOffset(sourcePoint);
  auto offsetCoord = [](std::string_view coord) {
    return "(" + std::string(coord) + " + textureGrainChildOffset)";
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
  auto radiusSource = params.radius * params.pixelsPerLocalUnit;
  float commonData[4] = {params.frequencyX, params.frequencyY, radiusSource, 0.0f};
  fragmentUniformData->setData("TextureGrainCommon", commonData);

  float geometryData[2] = {params.nodeCenter.x, params.nodeCenter.y};
  fragmentUniformData->setData("TextureGrainGeometry", geometryData);

  fragmentUniformData->setData("TextureGrainPixelsPerLocalUnit", params.pixelsPerLocalUnit);
  auto offset0 = TextureGrainSeedOffset(params.seed, 0);
  auto offset1 = TextureGrainSeedOffset(params.seed, 1);
  auto offset2 = TextureGrainSeedOffset(params.seed, 2);
  float offsetData01[4] = {offset0.x, offset0.y, offset1.x, offset1.y};
  fragmentUniformData->setData("TextureGrainOffsets01", offsetData01);
  float offsetData2[4] = {offset2.x, offset2.y, 0.0f, 0.0f};
  fragmentUniformData->setData("TextureGrainOffsets2", offsetData2);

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
