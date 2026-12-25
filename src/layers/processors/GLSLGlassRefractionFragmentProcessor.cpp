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
//  unless required by applicable law or agreed to in writing, software distributed under
//  the license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "GLSLGlassRefractionFragmentProcessor.h"
#include <cmath>

namespace tgfx {

PlacementPtr<GlassRefractionFragmentProcessor> GlassRefractionFragmentProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> source,
    PlacementPtr<GlassShapeGeometryFragmentProcessor> geometry, const GlassRefractionParams& params,
    const Matrix& coordMatrix) {
  if (allocator == nullptr || source == nullptr || geometry == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLGlassRefractionFragmentProcessor>(
      std::move(source), std::move(geometry), params, coordMatrix);
}

GLSLGlassRefractionFragmentProcessor::GLSLGlassRefractionFragmentProcessor(
    std::shared_ptr<TextureProxy> source,
    PlacementPtr<GlassShapeGeometryFragmentProcessor> geometry, const GlassRefractionParams& params,
    const Matrix& coordMatrix)
    : GlassRefractionFragmentProcessor(std::move(source), std::move(geometry), params,
                                       coordMatrix) {
}

void GLSLGlassRefractionFragmentProcessor::emitCode(EmitArgs& args) const {
  auto* fragBuilder = args.fragBuilder;
  auto common = args.uniformHandler->addUniform("GlassOpticsP0", UniformFormat::Float4,
                                                ShaderStage::Fragment);
  auto layerToSource = args.uniformHandler->addUniform("GlassOpticsP1", UniformFormat::Float2,
                                                       ShaderStage::Fragment);
  auto offsets = args.uniformHandler->addUniform("GlassOpticsP2", UniformFormat::Float4,
                                                 ShaderStage::Fragment);
  auto geometryMapping = args.uniformHandler->addUniform("GlassOpticsP3", UniformFormat::Float4,
                                                         ShaderStage::Fragment);
  auto& sourceSampler = (*args.textureSamplers)[0];
  auto texCoordName = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);

  fragBuilder->codeAppendf("highp vec2 sourceUV = %s * %s.xy;", texCoordName.c_str(),
                           common.c_str());
  fragBuilder->codeAppendf("highp vec2 glassUV = %s * %s.xy + %s.xy;", texCoordName.c_str(),
                           offsets.c_str(), geometryMapping.c_str());
  std::string geometryOutput = "glassGeometry";
  emitChild(geometryIndex, "vec4(glassUV, 0.0, 0.0)", &geometryOutput, args);
  // glassGeometry is vec4(refractDir.xy, offsetDist, lightResponse); see the geometry class doc.
  fragBuilder->codeAppendf("highp vec2 refractDir = %s.xy;", geometryOutput.c_str());
  fragBuilder->codeAppendf("highp float lightResponse = %s.w;", geometryOutput.c_str());
  // The geometry distance can exceed the physical bound on diagonal pixels. Constrain the scalar
  // distance before scaling the direction vector so the final vector stays within the bound that
  // sizes the background-filter outset. The SDF splay mix intentionally keeps the reference
  // shader's unnormalized length, which can be below one.
  fragBuilder->codeAppendf("highp float offsetDist = clamp(%s.z, 0.0, %s.w);",
                           geometryOutput.c_str(), common.c_str());
  fragBuilder->codeAppend("highp vec2 displacement = refractDir * offsetDist;");
  fragBuilder->codeAppendf(
      "highp vec2 uvOffset = vec2(displacement.x * %s.x, -displacement.y * %s.y);",
      layerToSource.c_str(), layerToSource.c_str());

  fragBuilder->codeAppend("highp vec3 finalColor;");
  fragBuilder->codeAppend("highp float srcAlpha;");
  if (params.dispersion >= 0.001f) {
    fragBuilder->codeAppend("highp vec4 dispersionSum = vec4(0.0);");
    fragBuilder->codeAppend("highp float dispersionWeight = 0.0;");
    fragBuilder->codeAppend("highp vec2 baseUV = sourceUV + uvOffset;");
    fragBuilder->codeAppendf("highp vec2 dispersionSpread = uvOffset * %s.z;", common.c_str());
    // The captured 8-tap tent has zero weights at the two endpoints (t = +-0.5); the six inner
    // taps carry the whole sum.
    fragBuilder->codeAppend("for (int i = 1; i <= 6; ++i) {");
    fragBuilder->codeAppend("  highp float t = float(i) / 7.0 - 0.5;");
    fragBuilder->codeAppend("  highp float weight = 1.0 - abs(t * 2.0);");
    fragBuilder->codeAppend("  highp vec2 uvR = baseUV + dispersionSpread * (t + 0.5);");
    fragBuilder->codeAppend("  highp vec2 uvG = baseUV + dispersionSpread * t;");
    fragBuilder->codeAppend("  highp vec2 uvB = baseUV + dispersionSpread * (t - 0.5);");
    fragBuilder->codeAppend("  highp vec4 srcR = ");
    fragBuilder->appendTextureLookup(sourceSampler, "uvR");
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppend("  highp vec4 srcG = ");
    fragBuilder->appendTextureLookup(sourceSampler, "uvG");
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppend("  highp vec4 srcB = ");
    fragBuilder->appendTextureLookup(sourceSampler, "uvB");
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppend("  highp float alpha = max(max(srcR.a, srcG.a), srcB.a);");
    fragBuilder->codeAppend("  dispersionSum += vec4(srcR.r, srcG.g, srcB.b, alpha) * weight;");
    fragBuilder->codeAppend("  dispersionWeight += weight;");
    fragBuilder->codeAppend("}");
    fragBuilder->codeAppend("finalColor = dispersionSum.rgb / dispersionWeight;");
    fragBuilder->codeAppend("srcAlpha = dispersionSum.a / dispersionWeight;");
  } else {
    fragBuilder->codeAppend("highp vec4 srcColor = ");
    fragBuilder->appendTextureLookup(sourceSampler, "sourceUV + uvOffset");
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppend("finalColor = srcColor.rgb;");
    fragBuilder->codeAppend("srcAlpha = srcColor.a;");
  }

  if (params.lightIntensity > 0.0f) {
    fragBuilder->codeAppendf("finalColor += vec3(lightResponse * %s.z);", offsets.c_str());
    // Coverage is applied after this shader. Keep the lit color premultiplied so a bright rim
    // cannot saturate partially covered pixels into a hard, jagged outline.
    fragBuilder->codeAppend("finalColor = clamp(finalColor, vec3(0.0), vec3(srcAlpha));");
  }
  fragBuilder->codeAppendf("%s = vec4(finalColor, srcAlpha);", args.outputColor.c_str());
}

void GLSLGlassRefractionFragmentProcessor::onSetData(UniformData*,
                                                     UniformData* fragmentUniformData) const {
  float sourceWidth = static_cast<float>(sourceProxy->width());
  float sourceHeight = static_cast<float>(sourceProxy->height());
  float commonData[4] = {1.0f / sourceWidth, 1.0f / sourceHeight, params.dispersion,
                         params.maxDisplacement};
  fragmentUniformData->setData("GlassOpticsP0", commonData);

  float layerToSourceX = params.layerPixelToSourcePixelX;
  float layerToSourceY = params.layerPixelToSourcePixelY;
  if (layerToSourceX <= 0.0f) {
    layerToSourceX = params.origWidth > 0.0f ? sourceWidth / params.origWidth : 1.0f;
  }
  if (layerToSourceY <= 0.0f) {
    layerToSourceY = params.origHeight > 0.0f ? sourceHeight / params.origHeight : 1.0f;
  }
  float layerToSourceData[2] = {layerToSourceX / sourceWidth, layerToSourceY / sourceHeight};
  fragmentUniformData->setData("GlassOpticsP1", layerToSourceData);

  float glassUVScaleX = params.glassUVScaleX > 0.0f ? params.glassUVScaleX : 1.0f / sourceWidth;
  float glassUVScaleY = params.glassUVScaleY > 0.0f ? params.glassUVScaleY : 1.0f / sourceHeight;
  float offsetData[4] = {glassUVScaleX, glassUVScaleY, params.lightIntensity,
                         params.frost / 100.0f};
  fragmentUniformData->setData("GlassOpticsP2", offsetData);
  float geometryMappingData[4] = {params.glassUVOffsetX, params.glassUVOffsetY, 0.0f, 0.0f};
  fragmentUniformData->setData("GlassOpticsP3", geometryMappingData);
}

}  // namespace tgfx
