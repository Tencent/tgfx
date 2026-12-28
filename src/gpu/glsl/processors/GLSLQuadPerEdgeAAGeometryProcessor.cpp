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

#include "GLSLQuadPerEdgeAAGeometryProcessor.h"

namespace tgfx {
PlacementPtr<QuadPerEdgeAAGeometryProcessor> QuadPerEdgeAAGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, AAType aa, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix, bool hasSubset) {
  return allocator->make<GLSLQuadPerEdgeAAGeometryProcessor>(width, height, aa, commonColor,
                                                             uvMatrix, hasSubset);
}

GLSLQuadPerEdgeAAGeometryProcessor::GLSLQuadPerEdgeAAGeometryProcessor(
    int width, int height, AAType aa, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix, bool hasSubset)
    : QuadPerEdgeAAGeometryProcessor(width, height, aa, commonColor, uvMatrix, hasSubset) {
}

void GLSLQuadPerEdgeAAGeometryProcessor::emitCode(EmitArgs& args) const {
  auto vertBuilder = args.vertBuilder;
  auto fragBuilder = args.fragBuilder;
  auto varyingHandler = args.varyingHandler;
  auto uniformHandler = args.uniformHandler;

  varyingHandler->emitAttributes(*this);

  auto& uvCoordsVar = uvCoord.empty() ? position : uvCoord;
  emitTransforms(args, vertBuilder, varyingHandler, uniformHandler, ShaderVar(uvCoordsVar));

  if (aa == AAType::Coverage) {
    auto coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
    vertBuilder->codeAppendf("%s = %s;", coverageVar.vsOut().c_str(), coverage.name().c_str());
    fragBuilder->codeAppendf("%s = vec4(%s);", args.outputCoverage.c_str(),
                             coverageVar.fsIn().c_str());
  } else {
    fragBuilder->codeAppendf("%s = vec4(1.0);", args.outputCoverage.c_str());
  }

  if (commonColor.has_value()) {
    auto colorName =
        args.uniformHandler->addUniform("Color", UniformFormat::Float4, ShaderStage::Fragment);
    fragBuilder->codeAppendf("%s = %s;", args.outputColor.c_str(), colorName.c_str());
  } else {
    auto colorVar = varyingHandler->addVarying("Color", SLType::Float4);
    vertBuilder->codeAppendf("%s = %s;", colorVar.vsOut().c_str(), color.name().c_str());
    fragBuilder->codeAppendf("%s = %s;", args.outputColor.c_str(), colorVar.fsIn().c_str());
  }

  // Emit the vertex position to the hardware in the normalized window coordinates it expects.
  args.vertBuilder->emitNormalizedPosition(position.name());
}

void GLSLQuadPerEdgeAAGeometryProcessor::setData(UniformData* vertexUniformData,
                                                 UniformData* fragmentUniformData,
                                                 FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix.value_or(Matrix::I()), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    fragmentUniformData->setData("Color", *commonColor);
  }
}

bool GLSLQuadPerEdgeAAGeometryProcessor::supportsStrictSubset() const {
  return !subset.empty();
}

void GLSLQuadPerEdgeAAGeometryProcessor::onSetSubsetData(UniformData* uniformData,
                                                         const CoordTransform* coordTransform,
                                                         int index) const {
  if (subset.empty()) {
    return;
  }
  auto suffix = std::to_string(index);
  uniformData->setData("texSubsetMatrix_" + suffix, coordTransform->matrix);
  auto textureMatrix = coordTransform->getPixelToTextureMatrix();
  float transform[4] = {textureMatrix.getScaleX(), textureMatrix.getScaleY(),
                        textureMatrix.getTranslateX(), textureMatrix.getTranslateY()};
  uniformData->setData("texSubsetTransform_" + suffix, transform);
}

std::optional<std::string> GLSLQuadPerEdgeAAGeometryProcessor::onEmitSubset(
    EmitArgs& args, const CoordTransform* coordTransform, int index) const {
  if (subset.empty()) {
    return std::nullopt;
  }
  auto suffix = std::to_string(index);
  auto varying = args.varyingHandler->addVarying("vTexSubset_" + suffix, SLType::Float4, true);
  auto uniformHandler = args.uniformHandler;
  auto pixelMatrixName = uniformHandler->addUniform("texSubsetMatrix_" + suffix,
                                                    UniformFormat::Float3x3, ShaderStage::Vertex);
  auto textureTransformName = uniformHandler->addUniform(
      "texSubsetTransform_" + suffix, UniformFormat::Float4, ShaderStage::Vertex);
  auto vertexBuilder = args.vertBuilder;
  const auto hasPerspective = coordTransform->matrix.hasPerspective();
  vertexBuilder->codeAppend("{");
  vertexBuilder->emitTransformedPoint("subsetLt", subset.name() + ".xy", pixelMatrixName,
                                      hasPerspective);
  vertexBuilder->emitTransformedPoint("subsetRb", subset.name() + ".zw", pixelMatrixName,
                                      hasPerspective);
  vertexBuilder->codeAppend("highp vec2 subsetMin = min(subsetLt, subsetRb);");
  vertexBuilder->codeAppend("highp vec2 subsetMax = max(subsetLt, subsetRb);");
  // Snap and inset in actual texture pixels before normalizing to texture coordinates, because
  // the half-texel inset is defined in texel units. If the subset is narrower than one texel,
  // pin both ends to the center to keep it non-empty after the inset.
  if (coordTransform->nearest) {
    vertexBuilder->codeAppend("subsetMin = floor(subsetMin);");
    vertexBuilder->codeAppend("subsetMax = ceil(subsetMax);");
  }
  vertexBuilder->codeAppend("highp vec2 subsetCenter = (subsetMin + subsetMax) * 0.5;");
  vertexBuilder->codeAppend("subsetMin = min(subsetMin + 0.5, subsetCenter);");
  vertexBuilder->codeAppend("subsetMax = max(subsetMax - 0.5, subsetCenter);");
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
