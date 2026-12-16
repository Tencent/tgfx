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

#include "GLSLGlassShapeGeometryFragmentProcessor.h"
#include <cmath>

namespace tgfx {
namespace {

void EmitGeometryCoordinates(FragmentShaderBuilder* fragBuilder, const std::string& inputColor,
                             const std::string& shape, const std::string& frame) {
  fragBuilder->codeAppendf("vec2 glassUV = %s.xy;", inputColor.c_str());
  fragBuilder->codeAppend("glassUV = vec2(glassUV.x, 1.0 - glassUV.y);");
  fragBuilder->codeAppendf("float halfW = %s.x;", shape.c_str());
  fragBuilder->codeAppendf("float halfH = %s.y;", shape.c_str());
  // The sampled content frame is the rounded tight raster frame, which can differ from the exact
  // shape bounds used by the fields and the analytical shape. The frame uniform maps content UV
  // into the exact shape-bounds frame centered on the shape.
  fragBuilder->codeAppendf("float px = (glassUV.x - 0.5) * %s.x + %s.z;", frame.c_str(),
                           frame.c_str());
  fragBuilder->codeAppendf("float py = (glassUV.y - 0.5) * %s.y - %s.w;", frame.c_str(),
                           frame.c_str());
}

// Emits the angular edge-light response used by both geometry paths: the light-facing edge with
// coefficient 1 and the back-side rim with 0.6.
std::string EmitFaceLight(FragmentShaderBuilder* fragBuilder) {
  auto name = fragBuilder->getMangledFunctionName("glassFaceLight");
  fragBuilder->addFunction("float " + name +
                           "(vec2 n, vec2 l) {\n"
                           "  float d = dot(n, l);\n"
                           "  return smoothstep(0.35, 1.0, d) + 0.6 * smoothstep(0.35, 1.0, -d);\n"
                           "}\n");
  return name;
}

// Shared bevel-to-rim blend used by both geometry paths. signedDistance is the normalized bevel
// distance: 0 at the outline and 1 at the inner edge of the bevel band.
std::string EmitEdgeMix(FragmentShaderBuilder* fragBuilder) {
  auto name = fragBuilder->getMangledFunctionName("glassEdgeMix");
  fragBuilder->addFunction("float " + name +
                           "(float signedDistance) {\n"
                           "  return smoothstep(0.0, 0.5, 1.0 - signedDistance);\n"
                           "}\n");
  return name;
}

// Shared edge-light response, including the soft dark band. bandRamp is the normalized inward
// intensity ramp; refractDir is the final refraction direction and may be zero on degenerate
// gradient pixels, where the edge term still lights the rim.
std::string EmitEdgeLighting(FragmentShaderBuilder* fragBuilder) {
  auto faceLight = EmitFaceLight(fragBuilder);
  auto name = fragBuilder->getMangledFunctionName("glassEdgeLighting");
  fragBuilder->addFunction(
      "float " + name +
      "(vec2 lightNormal, vec2 refractDir, vec2 lightDir, float edgeMix, float bandRamp) {\n"
      "  float edgeLight = edgeMix * " +
      faceLight +
      "(lightNormal, vec2(-lightDir.x, -lightDir.y));\n"
      "  float darkTerm = dot(refractDir, lightDir) * bandRamp * bandRamp * 0.05;\n"
      "  return edgeLight + darkTerm;\n"
      "}\n");
  return name;
}

}  // namespace

PlacementPtr<GlassSDFGeometryFragmentProcessor> GlassSDFGeometryFragmentProcessor::Make(
    BlockAllocator* allocator, GlassShapeType shapeType, const GlassSDFGeometryParams& params) {
  if (allocator == nullptr || shapeType == GlassShapeType::AlphaMask) {
    return nullptr;
  }
  return allocator->make<GLSLGlassSDFGeometryFragmentProcessor>(shapeType, params);
}

GLSLGlassSDFGeometryFragmentProcessor::GLSLGlassSDFGeometryFragmentProcessor(
    GlassShapeType shapeType, const GlassSDFGeometryParams& params)
    : GlassSDFGeometryFragmentProcessor(shapeType, params) {
}

void GLSLGlassSDFGeometryFragmentProcessor::emitCode(EmitArgs& args) const {
  auto* fragBuilder = args.fragBuilder;
  auto shape = args.uniformHandler->addUniform("GlassSDFShapeP0", UniformFormat::Float4,
                                               ShaderStage::Fragment);
  auto effect = args.uniformHandler->addUniform("GlassSDFShapeP1", UniformFormat::Float4,
                                                ShaderStage::Fragment);
  auto lightDir = args.uniformHandler->addUniform("GlassLightDir", UniformFormat::Float2,
                                                  ShaderStage::Fragment);
  auto frame = args.uniformHandler->addUniform("GlassShapeFrame", UniformFormat::Float4,
                                               ShaderStage::Fragment);

  std::string sdfFunction = fragBuilder->getMangledFunctionName("glassShapeSDF");
  if (shapeType == GlassShapeType::RoundedRect) {
    fragBuilder->addFunction("float " + sdfFunction +
                             "(float px, float py, float hw, float hh, float r) {\n"
                             "  float dx = abs(px) - hw + r;\n"
                             "  float dy = abs(py) - hh + r;\n"
                             "  float outside = length(max(vec2(dx, dy), vec2(0.0)));\n"
                             "  return outside + min(max(dx, dy), 0.0) - r;\n"
                             "}\n");
  } else {
    // Exact-ish ellipse distance in the first quadrant with a circle fallback near equal radii.
    // The first-order implicit approximation used previously overestimated interior distances for
    // eccentric ellipses and had a discontinuity near the center.
    fragBuilder->addFunction(
        "float " + sdfFunction +
        "(float px, float py, float hw, float hh) {\n"
        "  float maxRadius = max(hw, hh);\n"
        "  float minRadius = min(hw, hh);\n"
        "  float radiusDiff = maxRadius - minRadius;\n"
        "  float circleDistance = length(vec2(px, py)) - 0.5 * (hw + hh);\n"
        "  float lowerBlend = max(0.0001, maxRadius * 0.0001);\n"
        "  float upperBlend = max(0.001, maxRadius * 0.001);\n"
        "  if (radiusDiff <= lowerBlend) {\n"
        "    return circleDistance;\n"
        "  }\n"
        "  vec2 point = abs(vec2(px, py));\n"
        "  float normalized = length(vec2(px / hw, py / hh));\n"
        "  float signScale = normalized <= 1.0 ? -1.0 : 1.0;\n"
        "  vec2 ab = vec2(hw, hh);\n"
        "  if (point.x > point.y) {\n"
        "    point = point.yx;\n"
        "    ab = ab.yx;\n"
        "  }\n"
        "  float l = (ab.y - ab.x) * (ab.y + ab.x);\n"
        "  float m = ab.x * point.x / l;\n"
        "  float n = ab.y * point.y / l;\n"
        "  float m2 = m * m;\n"
        "  float n2 = n * n;\n"
        "  float c = (m2 + n2 - 1.0) / 3.0;\n"
        "  float c3 = c * c * c;\n"
        "  float q = c3 + m2 * n2 * 2.0;\n"
        "  float d = c3 + m2 * n2;\n"
        "  float g = m + m * n2;\n"
        "  float co;\n"
        "  if (d < 0.0) {\n"
        "    float h = acos(clamp(q / c3, -1.0, 1.0)) / 3.0;\n"
        "    float s = cos(h);\n"
        "    float t = sin(h) * sqrt(3.0);\n"
        "    float rx = sqrt(max(-c * (s + t + 2.0) + m2, 0.0));\n"
        "    float ry = sqrt(max(-c * (s - t + 2.0) + m2, 0.0));\n"
        "    co = (ry + sign(l) * rx + abs(g) / max(rx * ry, 0.000001) - m) * 0.5;\n"
        "  } else {\n"
        "    float h = 2.0 * m * n * sqrt(max(d, 0.0));\n"
        "    float s = sign(q + h) * pow(abs(q + h), 1.0 / 3.0);\n"
        "    float u = sign(q - h) * pow(abs(q - h), 1.0 / 3.0);\n"
        "    float rx = -s - u - c * 4.0 + 2.0 * m2;\n"
        "    float ry = (s - u) * sqrt(3.0);\n"
        "    float rm = sqrt(rx * rx + ry * ry);\n"
        "    co = (ry / sqrt(max(rm - rx, 0.000001)) + 2.0 * g / max(rm, 0.000001) - m) * 0.5;\n"
        "  }\n"
        "  float si = sqrt(max(1.0 - co * co, 0.0));\n"
        "  vec2 closest = ab * vec2(co, si);\n"
        "  float exactDistance = length(closest - point) * signScale;\n"
        "  float blend = smoothstep(lowerBlend, upperBlend, radiusDiff);\n"
        "  return mix(circleDistance, exactDistance, blend);\n"
        "}\n");
  }

  auto tentCoverage = fragBuilder->getMangledFunctionName("glassTentCoverage");
  fragBuilder->addFunction("float " + tentCoverage +
                           "(float d, float r) {\n"
                           "  if (d <= -r) return 0.0;\n"
                           "  if (d < 0.0) {\n"
                           "    float t = d + r;\n"
                           "    return 0.5 * t * t / (r * r);\n"
                           "  }\n"
                           "  if (d < r) {\n"
                           "    float t = r - d;\n"
                           "    return 1.0 - 0.5 * t * t / (r * r);\n"
                           "  }\n"
                           "  return 1.0;\n"
                           "}\n");
  EmitGeometryCoordinates(fragBuilder, args.inputColor, shape, frame);
  fragBuilder->codeAppendf("float cornerRadius = %s.z;", shape.c_str());
  if (shapeType == GlassShapeType::RoundedRect) {
    fragBuilder->codeAppendf("float outerSDF = %s(px, py, halfW, halfH, cornerRadius);",
                             sdfFunction.c_str());
  } else {
    fragBuilder->codeAppendf("float outerSDF = %s(px, py, halfW, halfH);", sdfFunction.c_str());
  }
  fragBuilder->codeAppendf("%s = vec4(0.0);", args.outputColor.c_str());
  // Mirror the height-field optical model analytically: a tent-blurred coverage gradient provides
  // the magnitude, the bevel distance mixes rim and inner displacement, and the pre-power height
  // gradient normal drives edge lighting. This keeps regular and arbitrary shapes visually
  // consistent without generating or sampling a field texture.
  fragBuilder->codeAppend("if (outerSDF < 0.0) {");
  fragBuilder->codeAppend("  float edgeDist = -outerSDF;");
  fragBuilder->codeAppendf("  float rd = max(%s.w, 0.0);", shape.c_str());
  fragBuilder->codeAppendf("  float refractionFactor = %s.x;", effect.c_str());
  fragBuilder->codeAppendf("  float effectiveSplay = %s.y;", effect.c_str());
  fragBuilder->codeAppendf("  float bevel = max(%s.z, 0.0);", effect.c_str());
  fragBuilder->codeAppend("  float smoothingRadius = round(clamp(rd * 0.5, 2.0, 64.0));");
  fragBuilder->codeAppend("  float gradientStep = clamp(rd, 1.0, 6.0);");
  fragBuilder->codeAppendf("  float coverageCenter = %s(edgeDist, smoothingRadius);",
                           tentCoverage.c_str());
  fragBuilder->codeAppendf(
      "  float heightGradient = (%s(edgeDist + gradientStep, smoothingRadius) -",
      tentCoverage.c_str());
  fragBuilder->codeAppendf("      %s(edgeDist - gradientStep, smoothingRadius)) /",
                           tentCoverage.c_str());
  fragBuilder->codeAppend("      (2.0 * gradientStep);");
  fragBuilder->codeAppend("  vec2 inwardNormal = vec2(0.0);");
  if (shapeType == GlassShapeType::Ellipse) {
    fragBuilder->codeAppend(
        "  vec2 sdfGradient = vec2(px / (halfW * halfW), py / (halfH * halfH));");
    fragBuilder->codeAppend("  float gradientLength = length(sdfGradient);");
    fragBuilder->codeAppend("  if (gradientLength > 0.000001) {");
    fragBuilder->codeAppend("    inwardNormal = -sdfGradient / gradientLength;");
    fragBuilder->codeAppend("  }");
  } else {
    fragBuilder->codeAppend("  vec2 absP = abs(vec2(px, py));");
    // Expand the corner radius by depth and bevel so sharp corners blend through a wide virtual
    // arc instead of flipping the normal across the medial diagonal. This matches the smoothed
    // height gradient of the height-field path and avoids a visible diagonal seam.
    fragBuilder->codeAppend(
        "  float r_effective = min(min(halfW, halfH), max(cornerRadius, max(rd, bevel)));");
    fragBuilder->codeAppend(
        "  vec2 cornerCenter = vec2(halfW - r_effective, halfH - r_effective);");
    fragBuilder->codeAppend("  vec2 relToCorner = absP - cornerCenter;");
    fragBuilder->codeAppend("  float compensation = max(-min(relToCorner.x, relToCorner.y), 0.0);");
    fragBuilder->codeAppend("  vec2 grad = relToCorner + vec2(compensation);");
    fragBuilder->codeAppend("  float gradientLength = length(grad);");
    fragBuilder->codeAppend("  if (gradientLength > 0.000001) {");
    fragBuilder->codeAppend(
        "    inwardNormal = -vec2(sign(px) * grad.x, sign(py) * grad.y) / gradientLength;");
    fragBuilder->codeAppend("  }");
  }
  fragBuilder->codeAppend("  float centerDistance = length(vec2(px, py));");
  fragBuilder->codeAppend(
      "  vec2 centerDir = centerDistance > 0.001 ? -vec2(px, py) / centerDistance : inwardNormal;");
  fragBuilder->codeAppend("  vec2 mixedNormal = mix(inwardNormal, centerDir, effectiveSplay);");
  fragBuilder->codeAppend("  vec2 lightNormal = mixedNormal / max(length(mixedNormal), 0.000001);");
  auto edgeMix = EmitEdgeMix(fragBuilder);
  fragBuilder->codeAppend("  float bevelSigned = bevel > 0.0 ?");
  fragBuilder->codeAppend("      clamp(edgeDist / max(0.7 * bevel, 0.0001), 0.0, 1.0) : 1.0;");
  fragBuilder->codeAppendf("  float edgeMix = bevel > 0.0 ? %s(bevelSigned) : 0.0;",
                           edgeMix.c_str());
  fragBuilder->codeAppend("  float bandRamp = clamp(2.0 * (1.0 - coverageCenter), 0.0, 1.0);");
  fragBuilder->codeAppend("  vec2 refractDir = vec2(0.0);");
  fragBuilder->codeAppend("  float offsetDist = 0.0;");
  fragBuilder->codeAppend("  if (heightGradient > 0.000001) {");
  fragBuilder->codeAppend("    vec2 opticalVector = mixedNormal * heightGradient;");
  fragBuilder->codeAppend("    opticalVector *= (rd - 1.0) * 0.5;");
  fragBuilder->codeAppend(
      "    opticalVector = sign(opticalVector) * pow(abs(opticalVector), vec2(1.4));");
  fragBuilder->codeAppend("    vec2 maxDisplacement = vec2(0.999 * rd);");
  fragBuilder->codeAppendf(
      "    vec2 rim = clamp(%s.x * opticalVector * rd, -maxDisplacement, maxDisplacement);",
      effect.c_str());
  fragBuilder->codeAppendf("    vec2 inner = %s.x * opticalVector * 0.2 * maxDisplacement;",
                           effect.c_str());
  fragBuilder->codeAppend("    vec2 displacement = mix(rim, inner, edgeMix);");
  fragBuilder->codeAppend("    offsetDist = length(displacement);");
  fragBuilder->codeAppend(
      "    refractDir = offsetDist > 0.000001 ? displacement / offsetDist : vec2(0.0);");
  fragBuilder->codeAppend("  }");
  fragBuilder->codeAppend("  float lightResponse = 0.0;");
  if (params.enableEdgeLighting) {
    auto edgeLighting = EmitEdgeLighting(fragBuilder);
    fragBuilder->codeAppendf(
        "  lightResponse = %s(lightNormal, refractDir, %s.xy, edgeMix, bandRamp);",
        edgeLighting.c_str(), lightDir.c_str());
  }
  fragBuilder->codeAppendf("  %s = vec4(refractDir, offsetDist, lightResponse);",
                           args.outputColor.c_str());
  fragBuilder->codeAppend("}");
}

void GLSLGlassSDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  float shapeData[4] = {params.halfW, params.halfH, params.cornerRadius, params.glassThickness};
  fragmentUniformData->setData("GlassSDFShapeP0", shapeData);
  float effectData[4] = {params.refractionFactor, params.splay, params.bevelSize, 0.0f};
  fragmentUniformData->setData("GlassSDFShapeP1", effectData);
  float angle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  float lightDirData[2] = {std::sin(angle), std::cos(angle)};
  fragmentUniformData->setData("GlassLightDir", lightDirData);
  float frameData[4] = {params.frameWidth > 0.0f ? params.frameWidth : params.halfW * 2.0f,
                        params.frameHeight > 0.0f ? params.frameHeight : params.halfH * 2.0f,
                        params.frameShiftX, params.frameShiftY};
  fragmentUniformData->setData("GlassShapeFrame", frameData);
}

PlacementPtr<GlassHeightFieldGeometryFragmentProcessor>
GlassHeightFieldGeometryFragmentProcessor::Make(BlockAllocator* allocator,
                                                std::shared_ptr<TextureProxy> heightField,
                                                std::shared_ptr<TextureProxy> bevelField,
                                                const GlassHeightFieldGeometryParams& params) {
  if (allocator == nullptr || heightField == nullptr || bevelField == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLGlassHeightFieldGeometryFragmentProcessor>(
      std::move(heightField), std::move(bevelField), params);
}

GLSLGlassHeightFieldGeometryFragmentProcessor::GLSLGlassHeightFieldGeometryFragmentProcessor(
    std::shared_ptr<TextureProxy> heightField, std::shared_ptr<TextureProxy> bevelField,
    const GlassHeightFieldGeometryParams& params)
    : GlassHeightFieldGeometryFragmentProcessor(std::move(heightField), std::move(bevelField),
                                                params) {
}

void GLSLGlassHeightFieldGeometryFragmentProcessor::emitCode(EmitArgs& args) const {
  auto* fragBuilder = args.fragBuilder;
  auto shape = args.uniformHandler->addUniform("GlassHeightShapeP0", UniformFormat::Float4,
                                               ShaderStage::Fragment);
  auto effect = args.uniformHandler->addUniform("GlassHeightShapeP1", UniformFormat::Float4,
                                                ShaderStage::Fragment);
  auto fieldMapping = args.uniformHandler->addUniform("GlassHeightFieldMapping",
                                                      UniformFormat::Float4, ShaderStage::Fragment);
  auto fieldOrigin = args.uniformHandler->addUniform("GlassHeightFieldOrigin",
                                                     UniformFormat::Float2, ShaderStage::Fragment);
  auto lightDir = args.uniformHandler->addUniform("GlassLightDir", UniformFormat::Float2,
                                                  ShaderStage::Fragment);
  auto& heightSampler = (*args.textureSamplers)[0];
  auto& bevelSampler = (*args.textureSamplers)[1];
  auto bevelMapping = args.uniformHandler->addUniform("GlassBevelFieldMapping",
                                                      UniformFormat::Float4, ShaderStage::Fragment);
  auto frame = args.uniformHandler->addUniform("GlassShapeFrame", UniformFormat::Float4,
                                               ShaderStage::Fragment);
  EmitGeometryCoordinates(fragBuilder, args.inputColor, shape, frame);
  fragBuilder->codeAppend("const vec3 UNPACK24 = vec3(1.0, 1.0/255.0, 1.0/65025.0);");
  fragBuilder->codeAppend(
      "vec2 maskUV = vec2((px + halfW) / (2.0 * halfW), 1.0 - (py + halfH) / (2.0 * halfH));");
  fragBuilder->codeAppendf("vec2 fullFieldPixel = maskUV * vec2(%s.x, %s.y);", fieldMapping.c_str(),
                           fieldMapping.c_str());
  fragBuilder->codeAppendf("vec2 fieldUV = (fullFieldPixel - %s) / vec2(%s.z, %s.w);",
                           fieldOrigin.c_str(), fieldMapping.c_str(), fieldMapping.c_str());
  fragBuilder->codeAppendf("float refractionDistance = %s.z;", effect.c_str());
  fragBuilder->codeAppend("float gradientStepLayerPixels = clamp(refractionDistance, 1.0, 6.0);");
  fragBuilder->codeAppendf(
      "vec2 gradientUVStep = gradientStepLayerPixels / %s.zw / vec2(%s.z, %s.w);", shape.c_str(),
      fieldMapping.c_str(), fieldMapping.c_str());
  fragBuilder->codeAppend("vec4 packedRight = ");
  fragBuilder->appendTextureLookup(heightSampler, "fieldUV + vec2(gradientUVStep.x, 0.0)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("vec4 packedLeft = ");
  fragBuilder->appendTextureLookup(heightSampler, "fieldUV - vec2(gradientUVStep.x, 0.0)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("vec4 packedLower = ");
  fragBuilder->appendTextureLookup(heightSampler, "fieldUV - vec2(0.0, gradientUVStep.y)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("vec4 packedUpper = ");
  fragBuilder->appendTextureLookup(heightSampler, "fieldUV + vec2(0.0, gradientUVStep.y)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("float heightRight = dot(packedRight.rgb, UNPACK24);");
  fragBuilder->codeAppend("float heightLeft = dot(packedLeft.rgb, UNPACK24);");
  fragBuilder->codeAppend("float heightLower = dot(packedLower.rgb, UNPACK24);");
  fragBuilder->codeAppend("float heightUpper = dot(packedUpper.rgb, UNPACK24);");
  fragBuilder->codeAppend(
      "vec2 gradient = vec2(heightRight - heightLeft, heightLower - heightUpper) /");
  fragBuilder->codeAppend("    (2.0 * gradientStepLayerPixels);");
  fragBuilder->codeAppend("float gradientLength = length(gradient);");
  fragBuilder->codeAppendf("vec2 bevelUV = maskUV * %s.xy + %s.zw;", bevelMapping.c_str(),
                           bevelMapping.c_str());
  fragBuilder->codeAppend("float encodedDistance = ");
  fragBuilder->appendTextureLookup(bevelSampler, "bevelUV");
  fragBuilder->codeAppend(".a;");
  // The captured shader maps bevel alpha to [-1, 1] and mixes rim/inner inside smoothstep(0, 0.5).
  fragBuilder->codeAppend("float bevelSigned = encodedDistance * 2.0 - 1.0;");
  auto edgeMix = EmitEdgeMix(fragBuilder);
  fragBuilder->codeAppendf("float edgeMix = %s(bevelSigned);", edgeMix.c_str());
  fragBuilder->codeAppend(
      "float coverageCenter = (heightRight + heightLeft + heightLower + heightUpper) * 0.25;");
  fragBuilder->codeAppend("float bandRamp = clamp(2.0 * (1.0 - coverageCenter), 0.0, 1.0);");
  fragBuilder->codeAppend("vec2 gradientDir = vec2(0.0);");
  fragBuilder->codeAppend("if (gradientLength > 0.000001) {");
  fragBuilder->codeAppend("  gradientDir = gradient / gradientLength;");
  fragBuilder->codeAppend("}");
  fragBuilder->codeAppend("float centerDistance = length(vec2(px, py));");
  fragBuilder->codeAppend(
      "vec2 centerDir = centerDistance > 0.001 ? -vec2(px, py) / centerDistance : gradientDir;");
  fragBuilder->codeAppendf("vec2 mixedNormal = mix(gradientDir, centerDir, %s.y);", effect.c_str());
  fragBuilder->codeAppend("vec2 lightNormal = mixedNormal / max(length(mixedNormal), 0.000001);");
  fragBuilder->codeAppend("vec2 refractDir = vec2(0.0);");
  fragBuilder->codeAppend("float offsetDist = 0.0;");
  fragBuilder->codeAppend("if (gradientLength > 0.000001) {");
  fragBuilder->codeAppend("  vec2 opticalVector = mixedNormal * gradientLength;");
  fragBuilder->codeAppend("  opticalVector *= (refractionDistance - 1.0) * 0.5;");
  fragBuilder->codeAppend(
      "  opticalVector = sign(opticalVector) * pow(abs(opticalVector), vec2(1.4));");
  fragBuilder->codeAppend("  vec2 maxDisplacement = vec2(0.999 * refractionDistance);");
  fragBuilder->codeAppendf(
      "  vec2 rim = clamp(%s.x * opticalVector * refractionDistance, -maxDisplacement, "
      "maxDisplacement);",
      effect.c_str());
  fragBuilder->codeAppendf("  vec2 inner = %s.x * opticalVector * 0.2 * maxDisplacement;",
                           effect.c_str());
  fragBuilder->codeAppend("  vec2 displacement = mix(rim, inner, edgeMix);");
  fragBuilder->codeAppend("  offsetDist = length(displacement);");
  fragBuilder->codeAppend(
      "  refractDir = offsetDist > 0.000001 ? displacement / offsetDist : vec2(0.0);");
  fragBuilder->codeAppend("}");
  fragBuilder->codeAppend("float lightResponse = 0.0;");
  if (params.enableEdgeLighting) {
    auto edgeLighting = EmitEdgeLighting(fragBuilder);
    fragBuilder->codeAppendf(
        "lightResponse = %s(lightNormal, refractDir, %s.xy, edgeMix, bandRamp);",
        edgeLighting.c_str(), lightDir.c_str());
  }
  fragBuilder->codeAppendf("%s = vec4(refractDir, offsetDist, lightResponse);",
                           args.outputColor.c_str());
}

void GLSLGlassHeightFieldGeometryFragmentProcessor::onSetData(
    UniformData*, UniformData* fragmentUniformData) const {
  float shapeData[4] = {params.halfW, params.halfH, params.fieldPixelToLayerPixelX,
                        params.fieldPixelToLayerPixelY};
  fragmentUniformData->setData("GlassHeightShapeP0", shapeData);
  float effectData[4] = {params.refractionFactor, params.splay, params.glassThickness, 0.0f};
  fragmentUniformData->setData("GlassHeightShapeP1", effectData);
  float mappingData[4] = {params.fullWidth, params.fullHeight, params.textureWidth,
                          params.textureHeight};
  fragmentUniformData->setData("GlassHeightFieldMapping", mappingData);
  float originData[2] = {params.textureOriginX, params.textureOriginY};
  fragmentUniformData->setData("GlassHeightFieldOrigin", originData);
  float bevelMapping[4] = {params.bevelFullWidth / params.bevelTextureWidth,
                           params.bevelFullHeight / params.bevelTextureHeight,
                           -params.bevelTextureOriginX / params.bevelTextureWidth,
                           -params.bevelTextureOriginY / params.bevelTextureHeight};
  fragmentUniformData->setData("GlassBevelFieldMapping", bevelMapping);
  float angle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  float lightDirData[2] = {std::sin(angle), std::cos(angle)};
  fragmentUniformData->setData("GlassLightDir", lightDirData);
  float frameData[4] = {params.frameWidth > 0.0f ? params.frameWidth : params.halfW * 2.0f,
                        params.frameHeight > 0.0f ? params.frameHeight : params.halfH * 2.0f,
                        params.frameShiftX, params.frameShiftY};
  fragmentUniformData->setData("GlassShapeFrame", frameData);
}

}  // namespace tgfx
