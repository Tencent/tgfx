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

#include "GLSLCoordTransform.h"
#include "core/utils/Log.h"

namespace tgfx {
static constexpr char TexSubsetMatrixUniformPrefix[] = "texSubsetMatrix_";
static constexpr char TexSubsetTransformUniformPrefix[] = "texSubsetTransform_";

std::string GetTextureCoordExpression(FragmentProcessor::EmitArgs& args,
                                      const FragmentProcessor::TransformedCoord& transformedCoord,
                                      bool applyCoordFunc) {
  auto coordName = args.fragBuilder->emitPerspTextCoord(transformedCoord);
  if (applyCoordFunc && args.coordFunc) {
    coordName = args.coordFunc(coordName);
  }
  if (!transformedCoord.subset.empty()) {
    coordName = "clamp(" + coordName + ", " + transformedCoord.subset + ".xy, " +
                transformedCoord.subset + ".zw)";
  }
  return coordName;
}

void EmitInsetSubset(ShaderBuilder* builder, const char* minName, const char* maxName,
                     const std::string& insetExpression) {
  builder->codeAppend("{");
  builder->codeAppendf("highp vec2 insetCenter = (%s + %s) * 0.5;", minName, maxName);
  builder->codeAppendf("%s = min(%s + %s, insetCenter);", minName, minName,
                       insetExpression.c_str());
  builder->codeAppendf("%s = max(%s - %s, insetCenter);", maxName, maxName,
                       insetExpression.c_str());
  builder->codeAppend("}");
}

void SetStrictSubsetData(UniformData* uniformData, const CoordTransform* coordTransform,
                         int index) {
  auto suffix = std::to_string(index);
  uniformData->setData(TexSubsetMatrixUniformPrefix + suffix, coordTransform->matrix);
  // getPixelToTextureMatrix() only packs the texture-coordinate normalization and the optional
  // Y flip, which are pure scale and translation.
  auto textureMatrix = coordTransform->getPixelToTextureMatrix();
  DEBUG_ASSERT(textureMatrix.isScaleTranslate());
  float transform[4] = {textureMatrix.getScaleX(), textureMatrix.getScaleY(),
                        textureMatrix.getTranslateX(), textureMatrix.getTranslateY()};
  uniformData->setData(TexSubsetTransformUniformPrefix + suffix, transform);
}

std::string EmitStrictSubset(GeometryProcessor::EmitArgs& args, const std::string& subsetName,
                             const CoordTransform* coordTransform, int index) {
  auto suffix = std::to_string(index);
  auto varying = args.varyingHandler->addVarying("vTexSubset_" + suffix, SLType::Float4, true);
  auto uniformHandler = args.uniformHandler;
  auto pixelMatrixName = uniformHandler->addUniform(TexSubsetMatrixUniformPrefix + suffix,
                                                    UniformFormat::Float3x3, ShaderStage::Vertex);
  auto textureTransformName = uniformHandler->addUniform(
      TexSubsetTransformUniformPrefix + suffix, UniformFormat::Float4, ShaderStage::Vertex);
  auto vertexBuilder = args.vertBuilder;
  const auto hasPerspective = coordTransform->matrix.hasPerspective();
  vertexBuilder->codeAppend("{");
  vertexBuilder->emitTransformedPoint("subsetLt", subsetName + ".xy", pixelMatrixName,
                                      hasPerspective);
  vertexBuilder->emitTransformedPoint("subsetRb", subsetName + ".zw", pixelMatrixName,
                                      hasPerspective);
  vertexBuilder->codeAppend("highp vec2 subsetMin = min(subsetLt, subsetRb);");
  vertexBuilder->codeAppend("highp vec2 subsetMax = max(subsetLt, subsetRb);");
  // Snap and inset in actual texture pixels before normalizing to texture coordinates, because
  // the half-texel inset is defined in texel units. If the subset is narrower than one texel,
  // the inset would invert the range, so collapse that axis to its center, matching the free
  // function InsetSubsetRect.
  if (coordTransform->nearest) {
    vertexBuilder->codeAppend("subsetMin = floor(subsetMin);");
    vertexBuilder->codeAppend("subsetMax = ceil(subsetMax);");
  }
  EmitInsetSubset(vertexBuilder, "subsetMin", "subsetMax", "0.5");
  vertexBuilder->codeAppendf("highp vec4 subsetTransform = %s;", textureTransformName.c_str());
  vertexBuilder->codeAppend(
      "highp vec2 subsetTexMin = subsetMin * subsetTransform.xy + subsetTransform.zw;");
  vertexBuilder->codeAppend(
      "highp vec2 subsetTexMax = subsetMax * subsetTransform.xy + subsetTransform.zw;");
  vertexBuilder->codeAppend("subsetMin = min(subsetTexMin, subsetTexMax);");
  vertexBuilder->codeAppend("subsetMax = max(subsetTexMin, subsetTexMax);");
  vertexBuilder->codeAppendf("%s = vec4(subsetMin, subsetMax);", varying.vsOut().c_str());
  vertexBuilder->codeAppend("}");
  return varying.fsIn();
}
}  // namespace tgfx
