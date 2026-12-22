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

void EmitExactGeometryCoordinates(FragmentShaderBuilder* fragBuilder, const std::string& inputColor,
                                  const std::string& shape, const std::string& frame) {
  fragBuilder->codeAppendf("highp vec2 glassUV = %s.xy;", inputColor.c_str());
  fragBuilder->codeAppend("glassUV = vec2(glassUV.x, 1.0 - glassUV.y);");
  fragBuilder->codeAppendf("highp float halfW = %s.x;", shape.c_str());
  fragBuilder->codeAppendf("highp float halfH = %s.y;", shape.c_str());
  // The sampled content frame is the rounded tight raster frame, which can differ from the exact
  // shape bounds used by the fields and the analytical shape. The frame uniform maps content UV
  // into the exact shape-bounds frame centered on the shape.
  fragBuilder->codeAppendf("highp float px = (glassUV.x - 0.5) * %s.x + %s.z;", frame.c_str(),
                           frame.c_str());
  fragBuilder->codeAppendf("highp float py = (glassUV.y - 0.5) * %s.y - %s.w;", frame.c_str(),
                           frame.c_str());
}

// Emits the shared angular edge-light response used by both geometry paths: the light-facing edge
// with coefficient 1 and the back-side rim with 0.6. Sharing one emitter means retuning those
// coefficients changes the analytical SDF path and the mask/UDF path together.
std::string EmitFaceLight(FragmentShaderBuilder* fragBuilder) {
  auto name = fragBuilder->getMangledFunctionName("glassFaceLight");
  fragBuilder->addFunction("highp float " + name +
                           "(highp vec2 n, highp vec2 l) {\n"
                           "  highp float d = dot(n, l);\n"
                           "  return smoothstep(0.35, 1.0, d) + 0.6 * smoothstep(0.35, 1.0, -d);\n"
                           "}\n");
  return name;
}

// Shared bevel-to-rim blend for the UDF geometry path. bevelDistance is normalized bevel
// distance: 0 at the outline and 1 at the inner edge of the bevel band.
std::string EmitEdgeMix(FragmentShaderBuilder* fragBuilder) {
  auto name = fragBuilder->getMangledFunctionName("glassEdgeMix");
  fragBuilder->addFunction("highp float " + name +
                           "(highp float bevelDistance) {\n"
                           "  return smoothstep(0.0, 0.5, 1.0 - bevelDistance);\n"
                           "}\n");
  return name;
}

// Emits the optical displacement used by the UDF geometry path. The result packs the refraction
// direction and nonnegative offset distance into vec3(direction.xy, offsetDistance).
std::string EmitOpticalDisplacement(FragmentShaderBuilder* fragBuilder) {
  auto name = fragBuilder->getMangledFunctionName("glassOpticalDisplacement");
  fragBuilder->addFunction(
      "highp vec3 " + name +
      "(highp vec2 normal, highp float gradientMagnitude, highp float rd, highp float edgeMix, "
      "highp float refractionFactor) {\n"
      "  highp vec2 opticalVector = normal * gradientMagnitude;\n"
      "  opticalVector *= (rd - 1.0) * 0.5;\n"
      "  opticalVector = sign(opticalVector) * pow(abs(opticalVector), vec2(1.4));\n"
      "  highp vec2 maxDisplacement = vec2(0.999 * rd);\n"
      "  highp vec2 rim = clamp(refractionFactor * opticalVector * rd, -maxDisplacement, "
      "maxDisplacement);\n"
      "  highp vec2 inner = refractionFactor * opticalVector * 0.2 * maxDisplacement;\n"
      "  highp vec2 displacement = mix(rim, inner, edgeMix);\n"
      "  highp float offsetDist = length(displacement);\n"
      "  highp vec2 refractDir = offsetDist > 0.000001 ? displacement / offsetDist : vec2(0.0);\n"
      "  return vec3(refractDir, offsetDist);\n"
      "}\n");
  return name;
}

// Shared edge-light response used by both geometry paths, including the soft dark band. bandRamp
// is the outline-to-interior intensity ramp; refractDir is the final refraction direction and may
// be zero on degenerate gradient pixels while the edge term, driven by lightNormal, still lights
// the rim.
std::string EmitEdgeLighting(FragmentShaderBuilder* fragBuilder) {
  auto faceLight = EmitFaceLight(fragBuilder);
  auto name = fragBuilder->getMangledFunctionName("glassEdgeLighting");
  fragBuilder->addFunction(
      "highp float " + name +
      "(highp vec2 lightNormal, highp vec2 refractDir, highp vec2 lightDir, highp float edgeMix, "
      "highp float bandRamp) {\n"
      "  highp float edgeLight = edgeMix * " +
      faceLight +
      "(lightNormal, vec2(-lightDir.x, -lightDir.y));\n"
      "  highp float darkTerm = dot(refractDir, lightDir) * bandRamp * bandRamp * 0.05;\n"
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
    fragBuilder->addFunction("highp float " + sdfFunction +
                             "(highp float px, highp float py, highp float hw, highp float hh, "
                             "highp float r) {\n"
                             "  r = min(r, min(hw, hh));\n"
                             "  highp float dx = abs(px) - hw + r;\n"
                             "  highp float dy = abs(py) - hh + r;\n"
                             "  highp float outside = length(max(vec2(dx, dy), vec2(0.0)));\n"
                             "  return outside + min(max(dx, dy), 0.0) - r;\n"
                             "}\n");
  } else {
    // Stable closest-point ellipse distance. The closed-form cubic supplies the initial
    // parameter, followed by Newton refinement so float32 cancellation near the boundary cannot
    // bias the signed distance. The circle is only used when the radii are effectively equal.
    fragBuilder->addFunction(
        "highp float " + sdfFunction +
        "(highp float px, highp float py, highp float hw, highp float hh) {\n"
        "  highp float maxRadius = max(hw, hh);\n"
        "  highp float minRadius = min(hw, hh);\n"
        "  highp float radiusDiff = maxRadius - minRadius;\n"
        "  highp vec2 p = vec2(px, py);\n"
        "  highp float circleDistance = length(p) - 0.5 * (hw + hh);\n"
        "  if (radiusDiff <= 1e-6 * maxRadius) {\n"
        "    return circleDistance;\n"
        "  }\n"
        "  highp vec2 point = abs(p);\n"
        "  highp vec2 ab = vec2(hw, hh);\n"
        "  if (point.x > point.y) {\n"
        "    point = point.yx;\n"
        "    ab = ab.yx;\n"
        "  }\n"
        "  highp float l = (ab.y - ab.x) * (ab.y + ab.x);\n"
        "  highp float m = ab.x * point.x / l;\n"
        "  highp float n = ab.y * point.y / l;\n"
        "  highp float m2 = m * m;\n"
        "  highp float n2 = n * n;\n"
        "  highp float c = (m2 + n2 - 1.0) / 3.0;\n"
        "  highp float c3 = c * c * c;\n"
        "  highp float q = c3 + m2 * n2 * 2.0;\n"
        "  highp float d = c3 + m2 * n2;\n"
        "  highp float g = m + m * n2;\n"
        "  highp float co = 0.0;\n"
        "  if (d < 0.0) {\n"
        "    highp float h = acos(clamp(q / c3, -1.0, 1.0)) / 3.0;\n"
        "    highp float s = cos(h);\n"
        "    highp float t = sin(h) * sqrt(3.0);\n"
        "    highp float rx = sqrt(max(-c * (s + t + 2.0) + m2, 0.0));\n"
        "    highp float ry = sqrt(max(-c * (s - t + 2.0) + m2, 0.0));\n"
        "    co = (ry + sign(l) * rx + abs(g) / max(rx * ry, 0.000001) - m) * 0.5;\n"
        "  } else {\n"
        "    highp float h = 2.0 * m * n * sqrt(max(d, 0.0));\n"
        "    highp float s = sign(q + h) * pow(abs(q + h), 1.0 / 3.0);\n"
        "    highp float u = sign(q - h) * pow(abs(q - h), 1.0 / 3.0);\n"
        "    highp float rx = -s - u - c * 4.0 + 2.0 * m2;\n"
        "    highp float ry = (s - u) * sqrt(3.0);\n"
        "    highp float rm = sqrt(rx * rx + ry * ry);\n"
        "    co = (ry / sqrt(max(rm - rx, 0.000001)) + 2.0 * g / max(rm, 0.000001) - m) * 0.5;\n"
        "  }\n"
        "  highp float si = sqrt(max(1.0 - co * co, 0.0));\n"
        "  highp float parameter = atan(si, co);\n"
        "  for (int i = 0; i < 4; ++i) {\n"
        "    highp float ct = cos(parameter);\n"
        "    highp float st = sin(parameter);\n"
        "    highp vec2 offset = vec2(ab.x * ct - point.x, ab.y * st - point.y);\n"
        "    highp vec2 tangent = vec2(-ab.x * st, ab.y * ct);\n"
        "    highp vec2 curvature = vec2(-ab.x * ct, -ab.y * st);\n"
        "    highp float derivative = dot(offset, tangent);\n"
        "    highp float secondDerivative = dot(tangent, tangent) + dot(offset, curvature);\n"
        "    if (abs(secondDerivative) < 0.0000001) {\n"
        "      break;\n"
        "    }\n"
        "    parameter -= derivative / secondDerivative;\n"
        "  }\n"
        "  highp vec2 closest = vec2(ab.x * cos(parameter), ab.y * sin(parameter));\n"
        "  highp float exactDistance = length(closest - point);\n"
        "  highp float normalized = length(vec2(px / hw, py / hh));\n"
        "  return normalized <= 1.0 ? -exactDistance : exactDistance;\n"
        "}\n");
  }

  EmitExactGeometryCoordinates(fragBuilder, args.inputColor, shape, frame);
  fragBuilder->codeAppendf("highp float cornerRadius = %s.z;", shape.c_str());
  if (shapeType == GlassShapeType::RoundedRect) {
    fragBuilder->codeAppendf("highp float outerSDF = %s(px, py, halfW, halfH, cornerRadius);",
                             sdfFunction.c_str());
  } else {
    fragBuilder->codeAppendf("highp float outerSDF = %s(px, py, halfW, halfH);",
                             sdfFunction.c_str());
  }
  fragBuilder->codeAppendf("%s = vec4(0.0);", args.outputColor.c_str());
  // The analytical SDF path follows the regular-shape optical profile: a scalar rim/inner
  // displacement, a corner-amplified inward normal, and a separate splayed radial normal drives
  // the edge light and dark band. The profile is defined over the full domain: outside the base
  // shape the height and bevel clamps collapse the displacement to the weaker inner term, which
  // is what lets painted stroke coverage outside the base shape still receive glass.
  fragBuilder->codeAppend("  highp float edgeDist = -outerSDF;");
  fragBuilder->codeAppendf("  highp float rd = max(%s.w, 0.0001);", shape.c_str());
  fragBuilder->codeAppendf("  highp float refractionFactor = %s.x;", effect.c_str());
  fragBuilder->codeAppendf("  highp float effectiveSplay = %s.y;", effect.c_str());
  fragBuilder->codeAppendf("  highp float bevel = max(%s.z, 0.0);", effect.c_str());
  fragBuilder->codeAppend("  highp float heightT = clamp((rd + bevel - edgeDist) / rd, 0.0, 1.0);");
  fragBuilder->codeAppend(
      "  highp float rim = clamp(refractionFactor * rd * pow(heightT, 3.5), -0.999 * rd, "
      "0.999 * rd);");
  fragBuilder->codeAppend("  highp float inner = refractionFactor * 0.2 * 0.999 * rd;");
  fragBuilder->codeAppend("  highp float bevelT = clamp((bevel - edgeDist + 0.0001) /");
  fragBuilder->codeAppend("      max(0.7 * bevel + 0.0001, 0.00001), 0.0, 1.0);");
  fragBuilder->codeAppend("  highp float offsetDist = mix(rim, inner, bevelT);");
  fragBuilder->codeAppend("  highp vec2 gradientDir = vec2(0.0);");
  fragBuilder->codeAppend("  highp float gradientLength = 0.0;");
  fragBuilder->codeAppend("  highp vec2 lightNormal = vec2(0.0);");
  if (shapeType == GlassShapeType::Ellipse) {
    fragBuilder->codeAppend(
        "  highp vec2 sdfGradient = vec2(px / (halfW * halfW), py / (halfH * halfH));");
    fragBuilder->codeAppend("  gradientLength = length(sdfGradient);");
    fragBuilder->codeAppend("  if (gradientLength > 0.00001) {");
    fragBuilder->codeAppend("    gradientDir = -sdfGradient / gradientLength;");
    fragBuilder->codeAppend("    lightNormal = gradientDir;");
    fragBuilder->codeAppend("  }");
  } else {
    fragBuilder->codeAppend("  highp float expandedRadius = max(cornerRadius, max(rd, bevel));");
    fragBuilder->codeAppend("  highp float normalRadius = min(min(halfW, halfH), expandedRadius);");
    fragBuilder->codeAppend(
        "  highp vec2 normalCenter = vec2(halfW - normalRadius, halfH - normalRadius);");
    fragBuilder->codeAppend("  highp vec2 relToCorner = abs(vec2(px, py)) - normalCenter;");
    fragBuilder->codeAppend(
        "  highp vec2 grad = relToCorner + vec2(max(-min(relToCorner.x, relToCorner.y), 0.0));");
    fragBuilder->codeAppend(
        "  if (max(relToCorner.x, relToCorner.y) <= -bevel * step(expandedRadius, bevel)) {");
    fragBuilder->codeAppend("    grad = vec2(0.0);");
    fragBuilder->codeAppend("  }");
    fragBuilder->codeAppend("  gradientLength = length(grad);");
    fragBuilder->codeAppend("  if (gradientLength > 0.00001) {");
    // The distance-field gradient reverses across the medial axis of elongated rounded rectangles,
    // leaving a visible crease when the refraction distance reaches the axis. Fade straight-edge
    // normals near the axes over a short band derived from depth, while keeping radial corner
    // normals intact.
    fragBuilder->codeAppend(
        "    highp float fadeRadius = max(min(min(halfW, halfH), max(bevel, rd * 0.2)), 0.0001);");
    fragBuilder->codeAppend(
        "    highp float fadeX = grad.y > 0.0 ? 1.0 : smoothstep(0.0, fadeRadius, abs(px));");
    fragBuilder->codeAppend(
        "    highp float fadeY = grad.x > 0.0 ? 1.0 : smoothstep(0.0, fadeRadius, abs(py));");
    fragBuilder->codeAppend(
        "    gradientDir = -vec2(sign(px) * grad.x * fadeX, grad.y * fadeY * "
        "sign(py)) / gradientLength;");
    fragBuilder->codeAppend("  }");
    fragBuilder->codeAppend("  highp float lightRadius = min(min(halfW, halfH), cornerRadius);");
    fragBuilder->codeAppend(
        "  highp vec2 lightCenter = vec2(halfW - lightRadius, halfH - lightRadius);");
    fragBuilder->codeAppend("  highp vec2 lightRel = abs(vec2(px, py)) - lightCenter;");
    fragBuilder->codeAppend(
        "  highp vec2 lightGrad = lightRel + vec2(max(-min(lightRel.x, lightRel.y), 0.0));");
    fragBuilder->codeAppend(
        "  if (max(lightRel.x, lightRel.y) <= -bevel * step(cornerRadius, bevel)) {");
    fragBuilder->codeAppend("    lightGrad = vec2(0.0);");
    fragBuilder->codeAppend("  }");
    fragBuilder->codeAppend("  highp float lightGradLen = length(lightGrad);");
    fragBuilder->codeAppend("  if (lightGradLen > 0.00001) {");
    fragBuilder->codeAppend(
        "    lightNormal = -vec2(sign(px) * lightGrad.x, sign(py) * lightGrad.y) / "
        "lightGradLen;");
    fragBuilder->codeAppend("  }");
  }
  fragBuilder->codeAppend("  highp float centerDistance = length(vec2(px, py));");
  fragBuilder->codeAppend(
      "  highp vec2 centerDir = centerDistance > 0.00001 ? -vec2(px, py) / centerDistance : "
      "vec2(0.0);");
  fragBuilder->codeAppend("  highp vec2 refractDir = vec2(0.0);");
  fragBuilder->codeAppend("  if (gradientLength > 0.00001) {");
  fragBuilder->codeAppend("    refractDir = mix(gradientDir, centerDir, effectiveSplay);");
  fragBuilder->codeAppend("  } else {");
  fragBuilder->codeAppend("    refractDir = centerDir * effectiveSplay;");
  fragBuilder->codeAppend("  }");
  fragBuilder->codeAppend(
      "  highp float edgeWeight = smoothstep(-bevel - 0.001, -bevel * 0.2, -edgeDist);");
  fragBuilder->codeAppend(
      "  highp float darkRamp = clamp((rd - edgeDist) / max(rd - bevel + 0.0001, 0.00001), "
      "0.0, 1.0);");
  fragBuilder->codeAppend("  highp float lightResponse = 0.0;");
  if (params.enableEdgeLighting) {
    auto edgeLighting = EmitEdgeLighting(fragBuilder);
    fragBuilder->codeAppendf(
        "  lightResponse = %s(lightNormal, refractDir, %s.xy, edgeWeight, darkRamp);",
        edgeLighting.c_str(), lightDir.c_str());
  }
  fragBuilder->codeAppendf("  %s = vec4(refractDir, offsetDist, lightResponse);",
                           args.outputColor.c_str());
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
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> field,
    const GlassUDFGeometryParams& params) {
  if (allocator == nullptr || field == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLGlassUDFGeometryFragmentProcessor>(std::move(field), params);
}

GLSLGlassUDFGeometryFragmentProcessor::GLSLGlassUDFGeometryFragmentProcessor(
    std::shared_ptr<TextureProxy> field, const GlassUDFGeometryParams& params)
    : GlassUDFGeometryFragmentProcessor(std::move(field), params) {
}

void GLSLGlassUDFGeometryFragmentProcessor::emitCode(EmitArgs& args) const {
  auto* fragBuilder = args.fragBuilder;
  auto shape =
      args.uniformHandler->addUniform("GlassShapeP0", UniformFormat::Float4, ShaderStage::Fragment);
  auto effect =
      args.uniformHandler->addUniform("GlassShapeP1", UniformFormat::Float4, ShaderStage::Fragment);
  auto fieldMapping = args.uniformHandler->addUniform("GlassFieldMapping", UniformFormat::Float4,
                                                      ShaderStage::Fragment);
  auto smoothingRadiusUniform = args.uniformHandler->addUniform(
      "GlassSmoothingRadius", UniformFormat::Float, ShaderStage::Fragment);
  auto gradientStepUniform = args.uniformHandler->addUniform(
      "GlassGradientStep", UniformFormat::Float, ShaderStage::Fragment);
  auto bevelUniform =
      args.uniformHandler->addUniform("GlassBevel", UniformFormat::Float, ShaderStage::Fragment);
  auto lightDir = args.uniformHandler->addUniform("GlassLightDir", UniformFormat::Float2,
                                                  ShaderStage::Fragment);
  auto frame = args.uniformHandler->addUniform("GlassShapeFrame", UniformFormat::Float4,
                                               ShaderStage::Fragment);
  auto fieldSize = args.uniformHandler->addUniform("GlassFieldSize", UniformFormat::Float2,
                                                   ShaderStage::Fragment);
  auto& fieldSampler = (*args.textureSamplers)[0];

  EmitExactGeometryCoordinates(fragBuilder, args.inputColor, shape, frame);
  // The field packs the refraction height into RGB with 24-bit precision. The field core is
  // centered on the optical shape and may include transparent padding for outside stroke pixels.
  fragBuilder->codeAppend("const highp vec3 UNPACK24 = vec3(1.0, 1.0/255.0, 1.0/65025.0);");
  fragBuilder->codeAppend("highp vec2 fieldScale = vec2(max(" + fieldSize +
                          ".x, 0.0001),"
                          " max(" +
                          fieldSize + ".y, 0.0001));");
  fragBuilder->codeAppend(
      "highp vec2 coreUV = vec2(px / fieldScale.x + 0.5, 0.5 - py / fieldScale.y);");
  fragBuilder->codeAppendf("highp vec2 fieldUV = coreUV * %s.xy + %s.zw;", fieldMapping.c_str(),
                           fieldMapping.c_str());
  fragBuilder->codeAppend("highp vec4 packedCenter = ");
  fragBuilder->appendTextureLookup(fieldSampler, "fieldUV");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("highp float height = dot(packedCenter.rgb, UNPACK24);");
  fragBuilder->codeAppendf("highp vec2 gradientStep = vec2(max(%s, 0.0001));",
                           gradientStepUniform.c_str());
  fragBuilder->codeAppendf(
      "highp vec2 gradientUVStep = gradientStep * vec2(1.0 / fieldScale.x,"
      " 1.0 / fieldScale.y) * %s.xy;",
      fieldMapping.c_str());
  fragBuilder->codeAppend("highp vec4 packedRight = ");
  fragBuilder->appendTextureLookup(fieldSampler, "fieldUV + vec2(gradientUVStep.x, 0.0)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("highp vec4 packedLeft = ");
  fragBuilder->appendTextureLookup(fieldSampler, "fieldUV - vec2(gradientUVStep.x, 0.0)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("highp vec4 packedUp = ");
  fragBuilder->appendTextureLookup(fieldSampler, "fieldUV - vec2(0.0, gradientUVStep.y)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("highp vec4 packedDown = ");
  fragBuilder->appendTextureLookup(fieldSampler, "fieldUV + vec2(0.0, gradientUVStep.y)");
  fragBuilder->codeAppend(";");
  fragBuilder->codeAppend("highp float heightRight = dot(packedRight.rgb, UNPACK24);");
  fragBuilder->codeAppend("highp float heightLeft = dot(packedLeft.rgb, UNPACK24);");
  fragBuilder->codeAppend("highp float heightUp = dot(packedUp.rgb, UNPACK24);");
  fragBuilder->codeAppend("highp float heightDown = dot(packedDown.rgb, UNPACK24);");
  fragBuilder->codeAppend(
      "highp vec2 gradient = vec2((heightRight - heightLeft) / (2.0 * gradientStep.x),"
      " (heightUp - heightDown) / (2.0 * gradientStep.y));");
  fragBuilder->codeAppend("highp float gradientLength = length(gradient);");
  fragBuilder->codeAppendf("  highp float rd = max(%s.z, 0.0);", effect.c_str());
  fragBuilder->codeAppend("  highp float centerDistance = length(vec2(px, py));");
  fragBuilder->codeAppend(
      "  highp vec2 centerDirection = centerDistance > 0.001 ? -vec2(px, py) / centerDistance : "
      "vec2(0.0);");
  fragBuilder->codeAppendf("%s = vec4(0.0);", args.outputColor.c_str());
  std::string edgeLighting;
  if (params.enableEdgeLighting) {
    edgeLighting = EmitEdgeLighting(fragBuilder);
  }
  fragBuilder->codeAppend("if (gradientLength > 0.000001) {");
  fragBuilder->codeAppend("  highp vec2 gradientDir = gradient / gradientLength;");
  fragBuilder->codeAppend(
      "  highp vec2 centerDir = centerDistance > 0.001 ? centerDirection : gradientDir;");
  fragBuilder->codeAppendf("  highp vec2 mixedNormal = mix(gradientDir, centerDir, %s.y);",
                           effect.c_str());
  fragBuilder->codeAppend(
      "  if (dot(mixedNormal, mixedNormal) < 0.000000000001) { mixedNormal = gradientDir; }");
  fragBuilder->codeAppend(
      "  highp vec2 lightNormal = mixedNormal / max(length(mixedNormal), 0.000001);");
  fragBuilder->codeAppendf("  highp float smoothingRadius = %s;", smoothingRadiusUniform.c_str());
  fragBuilder->codeAppendf("  highp float bevel = max(%s, 0.0);", bevelUniform.c_str());
  fragBuilder->codeAppend(
      "  highp float edgeDist = max(0.0, smoothingRadius - gradientLength * smoothingRadius * "
      "smoothingRadius);");
  auto edgeMix = EmitEdgeMix(fragBuilder);
  fragBuilder->codeAppend("  highp float bevelDistance = bevel > 0.0 ?");
  fragBuilder->codeAppend("      clamp(edgeDist / max(0.7 * bevel, 0.0001), 0.0, 1.0) : 1.0;");
  fragBuilder->codeAppendf("  highp float edgeMix = bevel > 0.0 ? %s(bevelDistance) : 0.0;",
                           edgeMix.c_str());
  fragBuilder->codeAppend("  highp float bandRamp = clamp(2.0 * (1.0 - height), 0.0, 1.0);");
  auto opticalDisplacement = EmitOpticalDisplacement(fragBuilder);
  fragBuilder->codeAppendf(
      "  highp vec3 optical = %s(mixedNormal, gradientLength, rd, edgeMix, %s.x);",
      opticalDisplacement.c_str(), effect.c_str());
  fragBuilder->codeAppend("  highp vec2 refractDir = optical.xy;");
  fragBuilder->codeAppend("  highp float offsetDist = optical.z;");
  fragBuilder->codeAppend("  highp float lightResponse = 0.0;");
  if (params.enableEdgeLighting) {
    fragBuilder->codeAppendf(
        "  lightResponse = %s(lightNormal, refractDir, %s.xy, edgeMix, bandRamp);",
        edgeLighting.c_str(), lightDir.c_str());
  }
  fragBuilder->codeAppendf("  %s = vec4(refractDir, offsetDist, lightResponse);",
                           args.outputColor.c_str());
  // Outside the blurred optical field the samples are zero (height < 0.5 with no gradient).
  // Stroke coverage extending there still receives the same weak inner displacement as the SDF
  // outer branch; flat interior pixels have height near 1 and keep zero displacement.
  fragBuilder->codeAppend("} else if (height < 0.5) {");
  fragBuilder->codeAppendf("  highp float innerOffset = %s.x * 0.2 * 0.999 * rd;", effect.c_str());
  fragBuilder->codeAppend("  highp vec2 refractDir = centerDirection;");
  fragBuilder->codeAppend("  highp float offsetDist = innerOffset;");
  fragBuilder->codeAppend("  highp float lightResponse = 0.0;");
  if (params.enableEdgeLighting) {
    fragBuilder->codeAppendf("  lightResponse = %s(centerDirection, refractDir, %s.xy, 1.0, 1.0);",
                             edgeLighting.c_str(), lightDir.c_str());
  }
  fragBuilder->codeAppendf("  %s = vec4(refractDir, offsetDist, lightResponse);",
                           args.outputColor.c_str());
  fragBuilder->codeAppend("}");
}

void GLSLGlassUDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  float shapeData[4] = {params.halfW, params.halfH, params.udfPixelToLayerPixelX,
                        params.udfPixelToLayerPixelY};
  fragmentUniformData->setData("GlassShapeP0", shapeData);
  float effectData[4] = {params.refractionFactor, params.splay, params.glassThickness, 0.0f};
  fragmentUniformData->setData("GlassShapeP1", effectData);
  fragmentUniformData->setData("GlassSmoothingRadius", params.smoothingRadiusLayerPixels);
  fragmentUniformData->setData("GlassGradientStep", params.gradientStepLayerPixels);
  fragmentUniformData->setData("GlassBevel", params.bevelSize);
  float angle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  float lightDirData[2] = {std::sin(angle), std::cos(angle)};
  fragmentUniformData->setData("GlassLightDir", lightDirData);
  float textureWidth = static_cast<float>(fieldProxy->width());
  float textureHeight = static_cast<float>(fieldProxy->height());
  float frameWidth = params.frameWidth > 0.0f ? params.frameWidth : params.halfW * 2.0f;
  float frameHeight = params.frameHeight > 0.0f ? params.frameHeight : params.halfH * 2.0f;
  float fieldWidth = params.fieldWidth > 0.0f ? params.fieldWidth : frameWidth;
  float fieldHeight = params.fieldHeight > 0.0f ? params.fieldHeight : frameHeight;
  float coreWidth = std::round(fieldWidth / params.udfPixelToLayerPixelX);
  float coreHeight = std::round(fieldHeight / params.udfPixelToLayerPixelY);
  float scaleX = coreWidth / textureWidth;
  float scaleY = coreHeight / textureHeight;
  float maskUVData[4] = {scaleX, scaleY, -params.textureOriginX / textureWidth,
                         -params.textureOriginY / textureHeight};
  fragmentUniformData->setData("GlassFieldMapping", maskUVData);
  float frameData[4] = {frameWidth, frameHeight, params.frameShiftX, params.frameShiftY};
  fragmentUniformData->setData("GlassShapeFrame", frameData);
  float fieldSizeData[2] = {fieldWidth, fieldHeight};
  fragmentUniformData->setData("GlassFieldSize", fieldSizeData);
}

}  // namespace tgfx
