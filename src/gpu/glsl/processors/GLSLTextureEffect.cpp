/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "GLSLTextureEffect.h"
#include "core/utils/ColorSpaceHelper.h"
#include "core/utils/Log.h"
#include "gpu/glsl/GLSLCoordTransform.h"

namespace tgfx {
static constexpr char SubsetUniformName[] = "Subset";
static constexpr char AlphaStartUniformName[] = "AlphaStart";
static constexpr char Mat3ColorConversionUniformName[] = "Mat3ColorConversion";

static std::string EmitTextureCoord(FragmentProcessor::EmitArgs& args,
                                    const TextureCoordTransform& coordTransform,
                                    bool applyCoordFunc) {
  auto fragBuilder = args.fragBuilder;
  DEBUG_ASSERT(args.transformedCoords != nullptr && args.transformedCoords->count() == 1);
  const auto& transformedCoord = (*args.transformedCoords)[0];
  auto coordName = GetTextureCoordExpression(args, transformedCoord, applyCoordFunc);
  std::string subsetName;
  if (coordTransform.needsSubset()) {
    subsetName = args.uniformHandler->addUniform(SubsetUniformName, UniformFormat::Float4,
                                                 ShaderStage::Fragment);
  }
  fragBuilder->codeAppendf("highp vec2 finalCoord = %s;", coordName.c_str());
  if (!subsetName.empty()) {
    fragBuilder->codeAppendf("finalCoord = clamp(finalCoord, %s.xy, %s.zw);", subsetName.c_str(),
                             subsetName.c_str());
  }
  return "finalCoord";
}

static std::string EmitAlphaCoord(FragmentProcessor::EmitArgs& args,
                                  const std::string& finalCoordName) {
  auto alphaStartName = args.uniformHandler->addUniform(
      AlphaStartUniformName, UniformFormat::Float2, ShaderStage::Fragment);
  args.fragBuilder->codeAppendf("highp vec2 alphaVertexColor = %s + %s;", finalCoordName.c_str(),
                                alphaStartName.c_str());
  return "alphaVertexColor";
}

PlacementPtr<FragmentProcessor> TextureEffect::MakeRGBAAA(BlockAllocator* allocator,
                                                          std::shared_ptr<TextureProxy> proxy,
                                                          const SamplingArgs& args,
                                                          const Point& alphaStart,
                                                          const Matrix* uvMatrix) {
  if (proxy == nullptr) {
    return nullptr;
  }
  auto matrix = uvMatrix ? *uvMatrix : Matrix::I();
  return allocator->make<GLSLTextureEffect>(std::move(proxy), alphaStart, args.sampling,
                                            args.constraint, matrix, args.sampleArea);
}

GLSLTextureEffect::GLSLTextureEffect(std::shared_ptr<TextureProxy> proxy, const Point& alphaStart,
                                     const SamplingOptions& sampling, SrcRectConstraint constraint,
                                     const Matrix& uvMatrix, const std::optional<Rect>& sampleArea)
    : TextureEffect(std::move(proxy), sampling, constraint, alphaStart, uvMatrix, sampleArea) {
}

void GLSLTextureEffect::emitCode(EmitArgs& args) const {
  auto textureView = getTextureView();
  auto fragBuilder = args.fragBuilder;
  if (textureView == nullptr) {
    // emit a transparent color as the output color.
    fragBuilder->codeAppendf("%s = vec4(0.0);", args.outputColor.c_str());
    return;
  }
  if (textureView->isYUV()) {
    emitYUVTextureCode(args);
  } else {
    emitDefaultTextureCode(args);
  }
  if (textureProxy->isAlphaOnly()) {
    fragBuilder->codeAppendf("%s = %s.a * %s;", args.outputColor.c_str(), args.outputColor.c_str(),
                             args.inputColor.c_str());
  } else {
    fragBuilder->codeAppendf("%s = %s * %s.a;", args.outputColor.c_str(), args.outputColor.c_str(),
                             args.inputColor.c_str());
  }
}

void GLSLTextureEffect::emitDefaultTextureCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto& textureSampler = (*args.textureSamplers)[0];
  auto finalCoordName = EmitTextureCoord(args, coordTransform, /*applyCoordFunc=*/true);
  fragBuilder->codeAppend("vec4 color = ");
  fragBuilder->appendTextureLookup(textureSampler, finalCoordName);
  fragBuilder->codeAppend(";");
  if (coordTransform.hasAlphaStart()) {
    fragBuilder->codeAppend("color = clamp(color, 0.0, 1.0);");
    auto alphaVertexColor = EmitAlphaCoord(args, finalCoordName);
    fragBuilder->codeAppend("vec4 alpha = ");
    fragBuilder->appendTextureLookup(textureSampler, alphaVertexColor);
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppend("alpha = clamp(alpha, 0.0, 1.0);");
    fragBuilder->codeAppend("color = vec4(color.rgb * alpha.r, alpha.r);");
  }
  fragBuilder->codeAppendf("%s = color;", args.outputColor.c_str());
}

void GLSLTextureEffect::emitYUVTextureCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto uniformHandler = args.uniformHandler;
  auto yuvTexture = getYUVTexture();
  auto& textureSamplers = *args.textureSamplers;
  auto finalCoordName = EmitTextureCoord(args, coordTransform, /*applyCoordFunc=*/false);
  fragBuilder->codeAppend("vec3 yuv;");
  fragBuilder->codeAppend("yuv.x = ");
  fragBuilder->appendTextureLookup(textureSamplers[0], finalCoordName);
  fragBuilder->codeAppend(".r;");
  auto uvCoordName = finalCoordName;
  auto& transformedCoord = (*args.transformedCoords)[0];
  if (!transformedCoord.subset.empty() && !coordTransform.nearest) {
    auto chromaInsetName =
        uniformHandler->addUniform("ChromaInset", UniformFormat::Float2, ShaderStage::Fragment);
    auto& subsetName = transformedCoord.subset;
    fragBuilder->codeAppendf("highp vec2 chromaCenter = (%s.xy + %s.zw) * 0.5;", subsetName.c_str(),
                             subsetName.c_str());
    fragBuilder->codeAppendf("highp vec2 chromaMin = min(%s.xy + %s, chromaCenter);",
                             subsetName.c_str(), chromaInsetName.c_str());
    fragBuilder->codeAppendf("highp vec2 chromaMax = max(%s.zw - %s, chromaCenter);",
                             subsetName.c_str(), chromaInsetName.c_str());
    fragBuilder->codeAppendf("highp vec2 uvCoord = clamp(%s, chromaMin, chromaMax);",
                             finalCoordName.c_str());
    uvCoordName = "uvCoord";
  }
  if (yuvTexture->yuvFormat() == YUVFormat::I420) {
    fragBuilder->codeAppend("yuv.y = ");
    fragBuilder->appendTextureLookup(textureSamplers[1], uvCoordName);
    fragBuilder->codeAppend(".r;");
    fragBuilder->codeAppend("yuv.z = ");
    fragBuilder->appendTextureLookup(textureSamplers[2], uvCoordName);
    fragBuilder->codeAppend(".r;");
  } else if (yuvTexture->yuvFormat() == YUVFormat::NV12) {
    fragBuilder->codeAppend("yuv.yz = ");
    fragBuilder->appendTextureLookup(textureSamplers[1], uvCoordName);
    fragBuilder->codeAppend(".ra;");
  }
  if (IsLimitedYUVColorRange(yuvTexture->yuvColorSpace())) {
    fragBuilder->codeAppend("yuv.x -= (16.0 / 255.0);");
  }
  fragBuilder->codeAppend("yuv.yz -= vec2(0.5, 0.5);");
  auto mat3Name = uniformHandler->addUniform(Mat3ColorConversionUniformName,
                                             UniformFormat::Float3x3, ShaderStage::Fragment);
  fragBuilder->codeAppendf("vec3 rgb = clamp(%s * yuv, 0.0, 1.0);", mat3Name.c_str());
  if (!coordTransform.hasAlphaStart()) {
    fragBuilder->codeAppendf("%s = vec4(rgb, 1.0);", args.outputColor.c_str());
  } else {
    auto alphaVertexColor = EmitAlphaCoord(args, finalCoordName);
    fragBuilder->codeAppend("float yuv_a = ");
    fragBuilder->appendTextureLookup(textureSamplers[0], alphaVertexColor);
    fragBuilder->codeAppend(".r;");
    fragBuilder->codeAppend("yuv_a = (yuv_a - 16.0/255.0) / (219.0/255.0 - 1.0/255.0);");
    fragBuilder->codeAppend("yuv_a = clamp(yuv_a, 0.0, 1.0);");
    fragBuilder->codeAppendf("%s = vec4(rgb * yuv_a, yuv_a);", args.outputColor.c_str());
  }
}

void GLSLTextureEffect::onSetData(UniformData* /*vertexUniformData*/,
                                  UniformData* fragmentUniformData) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return;
  }
  if (auto alphaStart = coordTransform.getAlphaStart()) {
    fragmentUniformData->setData(AlphaStartUniformName, *alphaStart);
  }
  if (auto subset = coordTransform.getSubset(samplerState)) {
    fragmentUniformData->setData(SubsetUniformName, *subset);
  }
  auto yuvTexture = getYUVTexture();
  if (yuvTexture) {
    fragmentUniformData->setData(Mat3ColorConversionUniformName,
                                 GetYUVColorConversionMatrix(yuvTexture->yuvColorSpace()));
    if (coordTransform.constraint == SrcRectConstraint::Strict && !coordTransform.nearest) {
      auto yTexture = yuvTexture->getTextureAt(0);
      auto uvTexture = yuvTexture->getTextureAt(1);
      if (yTexture != nullptr && uvTexture != nullptr) {
        // Chroma planes are subsampled so their half-texel inset is larger than the Y plane's.
        float chromaInset[2] = {0.5f / static_cast<float>(uvTexture->width()) -
                                    0.5f / static_cast<float>(yTexture->width()),
                                0.5f / static_cast<float>(uvTexture->height()) -
                                    0.5f / static_cast<float>(yTexture->height())};
        fragmentUniformData->setData("ChromaInset", chromaInset);
      }
    }
  }
}
}  // namespace tgfx
