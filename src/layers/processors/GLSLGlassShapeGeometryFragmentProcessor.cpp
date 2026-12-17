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
                             const std::string& shape) {
  fragBuilder->codeAppendf("vec2 glassUV = %s.xy;", inputColor.c_str());
  fragBuilder->codeAppend("glassUV = vec2(glassUV.x, 1.0 - glassUV.y);");
  fragBuilder->codeAppendf("float halfW = %s.x;", shape.c_str());
  fragBuilder->codeAppendf("float halfH = %s.y;", shape.c_str());
  fragBuilder->codeAppend("vec2 glassPixel = glassUV * vec2(halfW * 2.0, halfH * 2.0);");
  fragBuilder->codeAppend("float px = glassPixel.x - halfW;");
  fragBuilder->codeAppend("float py = glassPixel.y - halfH;");
}

void EmitExactGeometryCoordinates(FragmentShaderBuilder* fragBuilder, const std::string& inputColor,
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

// Emits the shared angular edge-light response used by both geometry paths: the light-facing edge
// with coefficient 1 and the back-side rim with 0.6. Sharing one emitter means retuning those
// coefficients changes the analytical SDF path and the mask/UDF path together.
std::string EmitFaceLight(FragmentShaderBuilder* fragBuilder) {
  auto name = fragBuilder->getMangledFunctionName("glassFaceLight");
  fragBuilder->addFunction("float " + name +
                           "(vec2 n, vec2 l) {\n"
                           "  float d = dot(n, l);\n"
                           "  return smoothstep(0.35, 1.0, d) + 0.6 * smoothstep(0.35, 1.0, -d);\n"
                           "}\n");
  return name;
}

// Shared bevel-to-rim blend used by the analytical shape paths. signedDistance is the normalized
// bevel distance: 0 at the outline and 1 at the inner edge of the bevel band.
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

// Emits the shared edge-light band floor and falloff; returns the falloff function's name. The
// caller must declare `float edgeBand` in the current scope first, since the appended line assigns
// it; this emitter only writes the band floor and the falloff function, matching EmitFaceLight's
// style. Sharing one emitter keeps the analytical SDF path and the mask/UDF path from drifting
// apart: the band floor and the falloff slope below are defined in exactly one place.
std::string EmitEdgeBand(FragmentShaderBuilder* fragBuilder, const std::string& effectUniform) {
  fragBuilder->codeAppendf("edgeBand = max(1.0, %s.w);", effectUniform.c_str());
  auto name = fragBuilder->getMangledFunctionName("glassEdgeBandWeight");
  fragBuilder->addFunction("float " + name +
                           "(float edgeDistance, float band) {\n"
                           "  return smoothstep(-(band + 0.001), -0.2 * band, -edgeDistance);\n"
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
  EmitExactGeometryCoordinates(fragBuilder, args.inputColor, shape, frame);
  fragBuilder->codeAppendf("float cornerRadius = %s.z;", shape.c_str());
  if (shapeType == GlassShapeType::RoundedRect) {
    fragBuilder->codeAppendf("float outerSDF = %s(px, py, halfW, halfH, cornerRadius);",
                             sdfFunction.c_str());
  } else {
    fragBuilder->codeAppendf("float outerSDF = %s(px, py, halfW, halfH);", sdfFunction.c_str());
  }
  fragBuilder->codeAppendf("%s = vec4(0.0);", args.outputColor.c_str());
  // Evaluate the captured SDF optical model analytically: a tent-blurred coverage gradient
  // provides the magnitude, the bevel distance mixes rim and inner displacement, and the
  // pre-power height-gradient normal drives edge lighting.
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
    // arc instead of flipping the normal across the medial diagonal, avoiding a visible diagonal
    // seam.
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

PlacementPtr<GlassUDFGeometryFragmentProcessor> GlassUDFGeometryFragmentProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> mask,
    std::shared_ptr<TextureProxy> edgeMask, const GlassUDFGeometryParams& params,
    bool enableEdgeLighting) {
  if (allocator == nullptr || mask == nullptr) {
    return nullptr;
  }
  if (enableEdgeLighting && edgeMask == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLGlassUDFGeometryFragmentProcessor>(
      std::move(mask), std::move(edgeMask), params, enableEdgeLighting);
}

GLSLGlassUDFGeometryFragmentProcessor::GLSLGlassUDFGeometryFragmentProcessor(
    std::shared_ptr<TextureProxy> mask, std::shared_ptr<TextureProxy> edgeMask,
    const GlassUDFGeometryParams& params, bool enableEdgeLighting)
    : GlassUDFGeometryFragmentProcessor(std::move(mask), std::move(edgeMask), params,
                                        enableEdgeLighting) {
}

void GLSLGlassUDFGeometryFragmentProcessor::emitCode(EmitArgs& args) const {
  auto* fragBuilder = args.fragBuilder;
  auto shape =
      args.uniformHandler->addUniform("GlassShapeP0", UniformFormat::Float4, ShaderStage::Fragment);
  auto effect =
      args.uniformHandler->addUniform("GlassShapeP1", UniformFormat::Float4, ShaderStage::Fragment);
  auto fineMaskUV = args.uniformHandler->addUniform("GlassFineMaskUV", UniformFormat::Float4,
                                                    ShaderStage::Fragment);
  auto edgeSpan = args.uniformHandler->addUniform("GlassEdgeSpan", UniformFormat::Float2,
                                                  ShaderStage::Fragment);
  auto edgeMaskUV = args.uniformHandler->addUniform("GlassEdgeMaskUV", UniformFormat::Float4,
                                                    ShaderStage::Fragment);
  auto gradientRadius = args.uniformHandler->addUniform("GlassGradientRadius", UniformFormat::Float,
                                                        ShaderStage::Fragment);
  auto lightDir = args.uniformHandler->addUniform("GlassLightDir", UniformFormat::Float2,
                                                  ShaderStage::Fragment);
  auto& maskSampler = (*args.textureSamplers)[0];

  EmitGeometryCoordinates(fragBuilder, args.inputColor, shape);
  // The fine mask packs the refraction height into RGB with 24-bit precision; the edge mask
  // carries the edge light height in A.
  fragBuilder->codeAppend("const vec3 UNPACK24 = vec3(1.0, 1.0/255.0, 1.0/65025.0);");
  fragBuilder->codeAppend("vec2 maskUV = vec2(glassUV.x, 1.0 - glassUV.y);");
  fragBuilder->codeAppendf("vec2 fineUV = maskUV * %s.xy + %s.zw;", fineMaskUV.c_str(),
                           fineMaskUV.c_str());
  fragBuilder->codeAppend("vec4 packedCenter = ");
  fragBuilder->appendTextureLookup(maskSampler, "fineUV");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("float height = dot(packedCenter.rgb, UNPACK24);");
  fragBuilder->codeAppendf("vec2 gradientStep = vec2(max(%s, 0.0001));", gradientRadius.c_str());
  fragBuilder->codeAppendf(
      "vec2 gradientUVStep = gradientStep * vec2(0.5 / halfW, 0.5 / halfH) * %s.xy;",
      fineMaskUV.c_str());
  fragBuilder->codeAppend("vec4 packedRight = ");
  fragBuilder->appendTextureLookup(maskSampler, "fineUV + vec2(gradientUVStep.x, 0.0)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("vec4 packedUp = ");
  fragBuilder->appendTextureLookup(maskSampler, "fineUV - vec2(0.0, gradientUVStep.y)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("float deltaRight = dot(packedRight.rgb, UNPACK24) - height;");
  fragBuilder->codeAppend("float deltaUp = dot(packedUp.rgb, UNPACK24) - height;");
  fragBuilder->codeAppend("vec2 gradient = vec2(deltaRight, deltaUp) / gradientStep;");
  fragBuilder->codeAppend("float gradientLength = length(gradient);");
  fragBuilder->codeAppend("float gradientSignal = max(abs(deltaRight), abs(deltaUp));");
  fragBuilder->codeAppend("float gradientWeight = smoothstep(0.001, 0.005, gradientSignal);");
  fragBuilder->codeAppend("float edgeWeight = 0.0;");
  if (enableEdgeLighting) {
    auto& edgeSampler = (*args.textureSamplers)[1];
    fragBuilder->codeAppendf("vec2 edgeUV = maskUV * %s.xy + %s.zw;", edgeMaskUV.c_str(),
                             edgeMaskUV.c_str());
    fragBuilder->codeAppend("float edgeHeight = ");
    fragBuilder->appendTextureLookup(edgeSampler, "edgeUV");
    fragBuilder->codeAppend(".a;");
    // Sample half a span to each side so the center difference spans exactly the tent radius that
    // produced the edge field; dividing the height difference by that same span makes the
    // reconstructed distance independent of the radius.
    fragBuilder->codeAppendf(
        "vec2 edgeUVStep = %s * vec2(0.25 / max(halfW, 0.0001), 0.25 / max(halfH, 0.0001)) * "
        "%s.xy;",
        edgeSpan.c_str(), edgeMaskUV.c_str());
    fragBuilder->codeAppend("vec4 packedEdgeRight = ");
    fragBuilder->appendTextureLookup(edgeSampler, "edgeUV + vec2(edgeUVStep.x, 0.0)");
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppend("vec4 packedEdgeLeft = ");
    fragBuilder->appendTextureLookup(edgeSampler, "edgeUV - vec2(edgeUVStep.x, 0.0)");
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppend("vec4 packedEdgeUp = ");
    fragBuilder->appendTextureLookup(edgeSampler, "edgeUV - vec2(0.0, edgeUVStep.y)");
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppend("vec4 packedEdgeDown = ");
    fragBuilder->appendTextureLookup(edgeSampler, "edgeUV + vec2(0.0, edgeUVStep.y)");
    fragBuilder->codeAppend(";");
    fragBuilder->codeAppendf(
        "vec2 edgeGradient = vec2((packedEdgeRight.a - packedEdgeLeft.a) / max(%s.x, 0.0001),"
        " (packedEdgeUp.a - packedEdgeDown.a) / max(%s.y, 0.0001));",
        edgeSpan.c_str(), edgeSpan.c_str());
    fragBuilder->codeAppend("float edgeGradientLength = max(length(edgeGradient), 0.0001);");
    fragBuilder->codeAppend(
        "float edgeDistance = max((edgeHeight - 0.5) / edgeGradientLength, 0.0);");
    // The distance is in layer pixels, so the band is widened by the caller when the layer renders
    // at a reduced scale; without that the falloff collapses into a hard threshold.
    fragBuilder->codeAppend("float edgeBand;");
    auto edgeBandWeight = EmitEdgeBand(fragBuilder, effect);
    fragBuilder->codeAppendf("edgeWeight = %s(edgeDistance, edgeBand);", edgeBandWeight.c_str());
  }
  fragBuilder->codeAppendf("%s = vec4(0.0);", args.outputColor.c_str());
  fragBuilder->codeAppend("if (gradientLength > 0.000001 && gradientWeight > 0.000001) {");
  fragBuilder->codeAppend("  vec2 gradientDir = gradient / gradientLength;");
  fragBuilder->codeAppend("  float centerDistance = length(vec2(px, py));");
  fragBuilder->codeAppend(
      "  vec2 centerDir = centerDistance > 0.001 ? -vec2(px, py) / centerDistance : gradientDir;");
  fragBuilder->codeAppendf("  vec2 refractDir = mix(gradientDir, centerDir, %s.y);",
                           effect.c_str());
  fragBuilder->codeAppend("  float refractLength = length(refractDir);");
  fragBuilder->codeAppend(
      "  refractDir = refractLength < 0.000001 ? gradientDir : refractDir / refractLength;");
  fragBuilder->codeAppendf(
      "  float normalizedThickness = clamp(%s.z / max(min(halfW, halfH), 0.0001), 0.0, 1.0);",
      effect.c_str());
  // This UDF-only shallow-depth curve is intentional and scale-invariant. An external K scales both
  // glassThickness and minHalf, leaving normalizedThickness and therefore depthScale unchanged. At a
  // fixed shape size the curve is nonlinear in absolute depth, but it does not add a second K factor.
  // The SDF path does not use this profile, and this change does not claim profile equivalence.
  fragBuilder->codeAppend("  float depthScale = smoothstep(0.0, 0.1, normalizedThickness);");
  fragBuilder->codeAppendf("  float distance = %s.z * %s.x * depthScale * gradientWeight;",
                           effect.c_str(), effect.c_str());
  // Proximity can raise the profile above the physical bound; the refraction pass clamps the final
  // displacement to maxDisplacement, which also sizes the background-filter outset.
  fragBuilder->codeAppend(
      "  float proximity = (1.0 - height * height) * (1.0 - height * height) * 1.2;");
  fragBuilder->codeAppend("  float edgeLight = 0.0;");
  if (enableEdgeLighting) {
    // Same angular response as the analytical path, evaluated on the post-splay normalized
    // refractDir instead of an analytical face normal.
    auto faceLight = EmitFaceLight(fragBuilder);
    fragBuilder->codeAppendf("  edgeLight = edgeWeight * %s(-refractDir, %s.xy);",
                             faceLight.c_str(), lightDir.c_str());
  }
  fragBuilder->codeAppendf("  %s = vec4(refractDir, distance * proximity, edgeLight);",
                           args.outputColor.c_str());
  fragBuilder->codeAppend("}");
}

void GLSLGlassUDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  float shapeData[4] = {params.halfW, params.halfH, params.udfPixelToLayerPixelX,
                        params.udfPixelToLayerPixelY};
  fragmentUniformData->setData("GlassShapeP0", shapeData);
  float effectData[4] = {params.refractionFactor, params.splay, params.glassThickness,
                         params.edgeBandLayerPixels};
  fragmentUniformData->setData("GlassShapeP1", effectData);
  float gradientRadiusData = params.gradientSampleRadiusLayerPixels;
  fragmentUniformData->setData("GlassGradientRadius", gradientRadiusData);
  float angle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  float lightDirData[2] = {std::sin(angle), std::cos(angle)};
  fragmentUniformData->setData("GlassLightDir", lightDirData);
  float edgeSpanData[2] = {params.edgeSpanX, params.edgeSpanY};
  fragmentUniformData->setData("GlassEdgeSpan", edgeSpanData);
  float textureWidth = static_cast<float>(maskProxy->width());
  float textureHeight = static_cast<float>(maskProxy->height());
  float coreWidth = std::round(params.halfW * 2.0f / params.udfPixelToLayerPixelX);
  float coreHeight = std::round(params.halfH * 2.0f / params.udfPixelToLayerPixelY);
  float scaleX = coreWidth / textureWidth;
  float scaleY = coreHeight / textureHeight;
  float maskUVData[4] = {scaleX, scaleY, -params.textureOriginX / textureWidth,
                         -params.textureOriginY / textureHeight};
  fragmentUniformData->setData("GlassFineMaskUV", maskUVData);
  float edgeScaleX = 1.0f;
  float edgeScaleY = 1.0f;
  float edgeOriginX = params.edgeTextureOriginX;
  float edgeOriginY = params.edgeTextureOriginY;
  if (enableEdgeLighting && edgeMaskProxy != nullptr) {
    float edgeTextureWidth = static_cast<float>(edgeMaskProxy->width());
    float edgeTextureHeight = static_cast<float>(edgeMaskProxy->height());
    float edgeCoreWidth = std::round(params.halfW * 2.0f / params.edgePixelToLayerPixelX);
    float edgeCoreHeight = std::round(params.halfH * 2.0f / params.edgePixelToLayerPixelY);
    edgeScaleX = edgeCoreWidth / edgeTextureWidth;
    edgeScaleY = edgeCoreHeight / edgeTextureHeight;
    edgeOriginX = -params.edgeTextureOriginX / edgeTextureWidth;
    edgeOriginY = -params.edgeTextureOriginY / edgeTextureHeight;
  }
  float edgeMaskUVData[4] = {edgeScaleX, edgeScaleY, edgeOriginX, edgeOriginY};
  fragmentUniformData->setData("GlassEdgeMaskUV", edgeMaskUVData);
}

}  // namespace tgfx
