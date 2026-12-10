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

#include "GLSLTextureGrainNoiseFragmentProcessor.h"
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include "core/utils/TextureGrainNoise.h"
#include "gpu/resources/Resource.h"

namespace tgfx {

namespace {

std::shared_ptr<TextureView> GetTextureGrainGradientView(Context* context) {
  static const UniqueKey GradientViewKey = UniqueKey::Make();
  auto gradientView = Resource::Find<TextureView>(context, GradientViewKey);
  if (gradientView != nullptr) {
    return gradientView;
  }
  const auto& table = TextureGrainGradientTable();
  gradientView =
      TextureView::MakeRGBA(context, TextureGrainTableSize, TextureGrainTableSize, table.data(),
                            static_cast<size_t>(TextureGrainTableSize) * 4);
  if (gradientView != nullptr) {
    gradientView->assignUniqueKey(GradientViewKey);
  }
  return gradientView;
}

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
      "  highp vec2 topLeft = vec2(dot(g01.rg, offsetY), dot(g01.ba, offsetY));\n"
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

PlacementPtr<TextureGrainNoiseFragmentProcessor> TextureGrainNoiseFragmentProcessor::Make(
    BlockAllocator* allocator, Context* context, const TextureGrainParams& params,
    const Matrix& coordMatrix) {
  if (allocator == nullptr || context == nullptr) {
    return nullptr;
  }
  auto gradientView = GetTextureGrainGradientView(context);
  if (gradientView == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLTextureGrainNoiseFragmentProcessor>(std::move(gradientView), params,
                                                                 coordMatrix);
}

GLSLTextureGrainNoiseFragmentProcessor::GLSLTextureGrainNoiseFragmentProcessor(
    std::shared_ptr<TextureView> gradientView, const TextureGrainParams& params,
    const Matrix& coordMatrix)
    : TextureGrainNoiseFragmentProcessor(std::move(gradientView), params, coordMatrix) {
}

void GLSLTextureGrainNoiseFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto common = args.uniformHandler->addUniform("TextureGrainNoiseCommon", UniformFormat::Float4,
                                                ShaderStage::Fragment);
  auto geometry = args.uniformHandler->addUniform("TextureGrainNoiseGeometry",
                                                  UniformFormat::Float2, ShaderStage::Fragment);
  auto pixelsPerLocalUnit = args.uniformHandler->addUniform(
      "TextureGrainNoisePixelsPerLocalUnit", UniformFormat::Float, ShaderStage::Fragment);
  auto offsets01 = args.uniformHandler->addUniform("TextureGrainNoiseOffsets01",
                                                   UniformFormat::Float4, ShaderStage::Fragment);
  auto offsets2 = args.uniformHandler->addUniform("TextureGrainNoiseOffsets2",
                                                  UniformFormat::Float4, ShaderStage::Fragment);

  auto gradientName = fragBuilder->getMangledFunctionName("textureGrainGradient");
  auto noiseName = fragBuilder->getMangledFunctionName("textureGrainNoise");
  auto fbmName = fragBuilder->getMangledFunctionName("textureGrainFBM");
  auto gradientSampler = (*args.textureSamplers)[0];
  AppendNoiseFunctions(fragBuilder, gradientSampler, gradientName, noiseName, fbmName);

  auto sourcePoint = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  if (args.coordFunc) {
    sourcePoint = args.coordFunc(sourcePoint);
  }
  sourcePoint = applyCoordDisplacement(args, sourcePoint);
  fragBuilder->codeAppendf("highp vec2 textureGrainNoiseLocalPoint = %s / %s;", sourcePoint.c_str(),
                           pixelsPerLocalUnit.c_str());
  fragBuilder->codeAppendf(
      "highp vec2 textureGrainNoisePoint = (textureGrainNoiseLocalPoint - %s) * %s.xy;",
      geometry.c_str(), common.c_str());
  fragBuilder->codeAppendf(
      "highp vec2 textureGrainNoiseValue = %s(textureGrainNoisePoint, %s.xy, %s.zw, %s.xy);",
      fbmName.c_str(), offsets01.c_str(), offsets01.c_str(), offsets2.c_str());
  fragBuilder->codeAppendf("%s = vec4(textureGrainNoiseValue, 0.0, 1.0);",
                           args.outputColor.c_str());
}

void GLSLTextureGrainNoiseFragmentProcessor::onSetData(UniformData*,
                                                       UniformData* fragmentUniformData) const {
  float commonData[4] = {params.frequencyX, params.frequencyY, 0.0f, 0.0f};
  fragmentUniformData->setData("TextureGrainNoiseCommon", commonData);

  float geometryData[2] = {params.nodeCenter.x, params.nodeCenter.y};
  fragmentUniformData->setData("TextureGrainNoiseGeometry", geometryData);
  fragmentUniformData->setData("TextureGrainNoisePixelsPerLocalUnit", params.pixelsPerLocalUnit);

  auto offset0 = TextureGrainSeedOffset(params.seed, 0);
  auto offset1 = TextureGrainSeedOffset(params.seed, 1);
  auto offset2 = TextureGrainSeedOffset(params.seed, 2);
  float offsetData01[4] = {offset0.x, offset0.y, offset1.x, offset1.y};
  fragmentUniformData->setData("TextureGrainNoiseOffsets01", offsetData01);
  float offsetData2[4] = {offset2.x, offset2.y, 0.0f, 0.0f};
  fragmentUniformData->setData("TextureGrainNoiseOffsets2", offsetData2);
  setCoordDisplacementData(fragmentUniformData);
}

}  // namespace tgfx
