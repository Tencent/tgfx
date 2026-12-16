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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "GlassHeightFieldFragmentProcessor.h"

namespace tgfx {
namespace {

void EmitPack16(FragmentShaderBuilder* fragBuilder, const std::string& functionName) {
  fragBuilder->addFunction("vec2 " + functionName +
                           "(float value) {\n"
                           "  value = clamp(value, 1.0 / 65535.0, 1.0 - 1.0 / 65535.0);\n"
                           "  vec2 encoded = fract(vec2(1.0, 255.0) * value);\n"
                           "  encoded.x -= encoded.y / 255.0;\n"
                           "  return encoded;\n"
                           "}\n");
}

void EmitUnpack16(FragmentShaderBuilder* fragBuilder, const std::string& functionName) {
  fragBuilder->addFunction("float " + functionName +
                           "(vec2 value) {\n"
                           "  return dot(value, vec2(1.0, 1.0 / 255.0));\n"
                           "}\n");
}

void EmitPack24(FragmentShaderBuilder* fragBuilder, const std::string& functionName) {
  fragBuilder->addFunction("vec3 " + functionName +
                           "(float value) {\n"
                           "  value = clamp(value, 0.0, 1.0 - 1.0 / 16581375.0);\n"
                           "  vec3 encoded = fract(vec3(1.0, 255.0, 65025.0) * value);\n"
                           "  encoded.x -= encoded.y / 255.0;\n"
                           "  encoded.y -= encoded.z / 255.0;\n"
                           "  return encoded;\n"
                           "}\n");
}

struct FieldUniforms {
  std::string size;
  std::string origin;
  std::string pixelToLayer;
  std::string step;
};

FieldUniforms AddFieldUniforms(UniformHandler* uniformHandler) {
  FieldUniforms uniforms = {};
  uniforms.size = uniformHandler->addUniform("GlassHeightFieldSize", UniformFormat::Float2,
                                             ShaderStage::Fragment);
  uniforms.origin = uniformHandler->addUniform("GlassHeightFieldGridOrigin", UniformFormat::Float2,
                                               ShaderStage::Fragment);
  uniforms.pixelToLayer = uniformHandler->addUniform("GlassHeightPixelToLayer",
                                                     UniformFormat::Float2, ShaderStage::Fragment);
  uniforms.step = uniformHandler->addUniform("GlassHeightFieldStep", UniformFormat::Float2,
                                             ShaderStage::Fragment);
  return uniforms;
}

void SetFieldUniforms(const GlassHeightFieldProcessorParams& params, const Point& texelStep,
                      UniformData* uniformData) {
  float sizeData[2] = {static_cast<float>(params.width), static_cast<float>(params.height)};
  uniformData->setData("GlassHeightFieldSize", sizeData);
  float originData[2] = {params.fieldOrigin.x, params.fieldOrigin.y};
  uniformData->setData("GlassHeightFieldGridOrigin", originData);
  float pixelToLayerData[2] = {params.pixelToLayerPixel.x, params.pixelToLayerPixel.y};
  uniformData->setData("GlassHeightPixelToLayer", pixelToLayerData);
  float stepData[2] = {texelStep.x, texelStep.y};
  uniformData->setData("GlassHeightFieldStep", stepData);
}

Point GetChildTexelStep(const FragmentProcessor* childProcessor) {
  DEBUG_ASSERT(childProcessor != nullptr);
  DEBUG_ASSERT(childProcessor->numCoordTransforms() == 1);
  Point stepVectors[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
  auto matrix = childProcessor->coordTransform(0)->getTotalMatrix();
  matrix.mapPoints(stepVectors, 3);
  return {stepVectors[1].x - stepVectors[0].x, stepVectors[2].y - stepVectors[0].y};
}

class GlassHeightFieldSeedFragmentProcessor : public FragmentProcessor {
 public:
  GlassHeightFieldSeedFragmentProcessor(std::array<PlacementPtr<FragmentProcessor>, 9> coverage,
                                        const GlassHeightFieldProcessorParams& params)
      : FragmentProcessor(ClassID()), coordTransform(Matrix::I()), params(params) {
    addCoordTransform(&coordTransform);
    for (auto& child : coverage) {
      registerChildProcessor(std::move(child));
    }
  }

  std::string name() const override {
    return "GlassHeightFieldSeedFragmentProcessor";
  }

  void emitCode(EmitArgs& args) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  void onSetData(UniformData*, UniformData* fragmentUniformData) const override;

 private:
  CoordTransform coordTransform;
  GlassHeightFieldProcessorParams params = {};
};

void GlassHeightFieldSeedFragmentProcessor::emitCode(EmitArgs& args) const {
  auto* fragBuilder = args.fragBuilder;
  auto uniforms = AddFieldUniforms(args.uniformHandler);
  auto coordName = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  auto pack16Name = fragBuilder->getMangledFunctionName("glassHeightPack16");
  EmitPack16(fragBuilder, pack16Name);

  auto emitSample = [&](size_t childIndex, std::string& variableName,
                        const std::string& offsetExpression) {
    emitChild(
        childIndex, &variableName, args, [uniforms, offsetExpression](std::string_view coord) {
          return "(" + std::string(coord) + " + " + offsetExpression + " * " + uniforms.step + ")";
        });
  };

  fragBuilder->codeAppendf("vec2 fieldPixel = %s + %s;", coordName.c_str(),
                           uniforms.origin.c_str());
  std::string centerSample = "glassHeightSeedCenter";
  emitSample(0, centerSample, "vec2(0.0)");
  fragBuilder->codeAppendf("float CenterAlpha = %s.a;", centerSample.c_str());
  fragBuilder->codeAppend("bool CenterInside = CenterAlpha >= 0.5;");

  auto emitNeighbor = [&](size_t childIndex, const char* name, const char* offset) {
    std::string sample = std::string("glassHeightSeed") + name;
    emitSample(childIndex, sample, std::string("vec2(") + offset + ")");
    fragBuilder->codeAppendf("float %sAlpha = %s.a;", name, sample.c_str());
    fragBuilder->codeAppendf("bool %sInside = %sAlpha >= 0.5;", name, name);
  };
  emitNeighbor(1, "Right", "1.0, 0.0");
  emitNeighbor(2, "Left", "-1.0, 0.0");
  emitNeighbor(3, "Down", "0.0, 1.0");
  emitNeighbor(4, "Up", "0.0, -1.0");
  emitNeighbor(5, "LeftUp", "-1.0, -1.0");
  emitNeighbor(6, "RightUp", "1.0, -1.0");
  emitNeighbor(7, "LeftDown", "-1.0, 1.0");
  emitNeighbor(8, "RightDown", "1.0, 1.0");

  fragBuilder->codeAppend("float bestDistanceSquared = 1e20;");
  fragBuilder->codeAppend("vec2 bestBoundaryPixel = vec2(0.0);");
  auto considerName = fragBuilder->getMangledFunctionName("glassHeightConsiderBoundarySegment");
  fragBuilder->addFunction(
      "void " + considerName +
      "(vec2 start, vec2 end, vec2 fieldPixel, vec2 pixelToLayer,\n"
      "    inout float bestDistanceSquared, inout vec2 bestBoundaryPixel) {\n"
      "  vec2 segment = end - start;\n"
      "  float lengthSquared = dot(segment, segment);\n"
      "  float projection = lengthSquared > 0.000001\n"
      "      ? clamp(dot(fieldPixel - start, segment) / lengthSquared, 0.0, 1.0) : 0.0;\n"
      "  vec2 boundaryPixel = start + segment * projection;\n"
      "  vec2 deltaLayer = (boundaryPixel - fieldPixel) * pixelToLayer;\n"
      "  float distanceSquared = dot(deltaLayer, deltaLayer);\n"
      "  if (distanceSquared < bestDistanceSquared) {\n"
      "    bestDistanceSquared = distanceSquared;\n"
      "    bestBoundaryPixel = boundaryPixel;\n"
      "  }\n"
      "}\n");

  auto emitCell = [&](const char* suffix, const char* topLeftName, const char* topRightName,
                      const char* bottomRightName, const char* bottomLeftName,
                      const char* topLeftOffset, const char* topRightOffset,
                      const char* bottomRightOffset, const char* bottomLeftOffset) {
    std::string prefix = std::string("glassHeightMarch") + suffix;
    fragBuilder->codeAppendf("vec2 %sTop = vec2(0.0);", prefix.c_str());
    fragBuilder->codeAppendf("vec2 %sRight = vec2(0.0);", prefix.c_str());
    fragBuilder->codeAppendf("vec2 %sBottom = vec2(0.0);", prefix.c_str());
    fragBuilder->codeAppendf("vec2 %sLeft = vec2(0.0);", prefix.c_str());
    auto emitCrossing = [&](const char* edge, const char* firstAlphaName,
                            const char* secondAlphaName, const char* firstOffset,
                            const char* secondOffset) {
      fragBuilder->codeAppendf("if (%sInside != %sInside) {", firstAlphaName, secondAlphaName);
      fragBuilder->codeAppendf("  float denominator = %sAlpha - %sAlpha;", secondAlphaName,
                               firstAlphaName);
      fragBuilder->codeAppend("  float crossing = abs(denominator) > 0.000001 ?");
      fragBuilder->codeAppendf("      clamp((0.5 - %sAlpha) / denominator, 0.0, 1.0) : 0.5;",
                               firstAlphaName);
      fragBuilder->codeAppendf("  %s%s = fieldPixel + vec2(%s) +", prefix.c_str(), edge,
                               firstOffset);
      fragBuilder->codeAppendf("      (vec2(%s) - vec2(%s)) * crossing;", secondOffset,
                               firstOffset);
      fragBuilder->codeAppend("}");
    };
    emitCrossing("Top", topLeftName, topRightName, topLeftOffset, topRightOffset);
    emitCrossing("Right", topRightName, bottomRightName, topRightOffset, bottomRightOffset);
    emitCrossing("Bottom", bottomLeftName, bottomRightName, bottomLeftOffset, bottomRightOffset);
    emitCrossing("Left", topLeftName, bottomLeftName, topLeftOffset, bottomLeftOffset);

    fragBuilder->codeAppendf("int %sCase = (%sInside ? 1 : 0) | (%sInside ? 2 : 0) |",
                             prefix.c_str(), topLeftName, topRightName);
    fragBuilder->codeAppendf("    (%sInside ? 4 : 0) | (%sInside ? 8 : 0);", bottomRightName,
                             bottomLeftName);
    auto consider = [&](const char* start, const char* end) {
      fragBuilder->codeAppendf("  %s(%s%s, %s%s, fieldPixel, %s, bestDistanceSquared,",
                               considerName.c_str(), prefix.c_str(), start, prefix.c_str(), end,
                               uniforms.pixelToLayer.c_str());
      fragBuilder->codeAppend("      bestBoundaryPixel);");
    };
    fragBuilder->codeAppendf("if (%sCase == 1 || %sCase == 14) {", prefix.c_str(), prefix.c_str());
    consider("Top", "Left");
    fragBuilder->codeAppendf("} else if (%sCase == 2 || %sCase == 13) {", prefix.c_str(),
                             prefix.c_str());
    consider("Top", "Right");
    fragBuilder->codeAppendf("} else if (%sCase == 3 || %sCase == 12) {", prefix.c_str(),
                             prefix.c_str());
    consider("Left", "Right");
    fragBuilder->codeAppendf("} else if (%sCase == 4 || %sCase == 11) {", prefix.c_str(),
                             prefix.c_str());
    consider("Right", "Bottom");
    fragBuilder->codeAppendf("} else if (%sCase == 6 || %sCase == 9) {", prefix.c_str(),
                             prefix.c_str());
    consider("Top", "Bottom");
    fragBuilder->codeAppendf("} else if (%sCase == 7) {", prefix.c_str());
    consider("Left", "Bottom");
    fragBuilder->codeAppendf("} else if (%sCase == 8) {", prefix.c_str());
    consider("Bottom", "Left");
    fragBuilder->codeAppendf("} else if (%sCase == 5) {", prefix.c_str());
    fragBuilder->codeAppendf("  float average = (%sAlpha + %sAlpha + %sAlpha + %sAlpha) * 0.25;",
                             topLeftName, topRightName, bottomRightName, bottomLeftName);
    fragBuilder->codeAppend("  if (average >= 0.5) {");
    consider("Top", "Right");
    consider("Bottom", "Left");
    fragBuilder->codeAppend("  } else {");
    consider("Top", "Left");
    consider("Bottom", "Right");
    fragBuilder->codeAppend("  }");
    fragBuilder->codeAppendf("} else if (%sCase == 10) {", prefix.c_str());
    fragBuilder->codeAppendf("  float average = (%sAlpha + %sAlpha + %sAlpha + %sAlpha) * 0.25;",
                             topLeftName, topRightName, bottomRightName, bottomLeftName);
    fragBuilder->codeAppend("  if (average >= 0.5) {");
    consider("Top", "Left");
    consider("Bottom", "Right");
    fragBuilder->codeAppend("  } else {");
    consider("Top", "Right");
    consider("Bottom", "Left");
    fragBuilder->codeAppend("  }");
    fragBuilder->codeAppend("}");
  };
  emitCell("UpperLeft", "LeftUp", "Up", "Center", "Left", "-1.0, -1.0", "0.0, -1.0", "0.0, 0.0",
           "-1.0, 0.0");
  emitCell("UpperRight", "Up", "RightUp", "Right", "Center", "0.0, -1.0", "1.0, -1.0", "1.0, 0.0",
           "0.0, 0.0");
  emitCell("LowerRight", "Center", "Right", "RightDown", "Down", "0.0, 0.0", "1.0, 0.0", "1.0, 1.0",
           "0.0, 1.0");
  emitCell("LowerLeft", "Left", "Center", "Down", "LeftDown", "-1.0, 0.0", "0.0, 0.0", "0.0, 1.0",
           "-1.0, 1.0");

  fragBuilder->codeAppend("if (bestDistanceSquared < 1e19) {");
  fragBuilder->codeAppendf("  vec2 boundaryUV = (bestBoundaryPixel - %s) / %s;",
                           uniforms.origin.c_str(), uniforms.size.c_str());
  fragBuilder->codeAppendf("  %s = vec4(%s(boundaryUV.x), %s(boundaryUV.y));",
                           args.outputColor.c_str(), pack16Name.c_str(), pack16Name.c_str());
  fragBuilder->codeAppend("} else {");
  fragBuilder->codeAppendf("  %s = vec4(0.0);", args.outputColor.c_str());
  fragBuilder->codeAppend("}");
}

void GlassHeightFieldSeedFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  SetFieldUniforms(params, GetChildTexelStep(childProcessor(0)), fragmentUniformData);
}

class GlassHeightFieldJumpFragmentProcessor : public FragmentProcessor {
 public:
  GlassHeightFieldJumpFragmentProcessor(std::array<PlacementPtr<FragmentProcessor>, 9> seeds,
                                        const GlassHeightFieldProcessorParams& params)
      : FragmentProcessor(ClassID()), coordTransform(Matrix::I()), params(params) {
    addCoordTransform(&coordTransform);
    for (auto& child : seeds) {
      registerChildProcessor(std::move(child));
    }
  }

  std::string name() const override {
    return "GlassHeightFieldJumpFragmentProcessor";
  }

  void emitCode(EmitArgs& args) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  void onSetData(UniformData*, UniformData* fragmentUniformData) const override;

 private:
  CoordTransform coordTransform;
  GlassHeightFieldProcessorParams params = {};
};

void GlassHeightFieldJumpFragmentProcessor::emitCode(EmitArgs& args) const {
  auto* fragBuilder = args.fragBuilder;
  auto uniforms = AddFieldUniforms(args.uniformHandler);
  auto coordName = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  auto unpack16Name = fragBuilder->getMangledFunctionName("glassHeightUnpack16");
  EmitUnpack16(fragBuilder, unpack16Name);
  auto considerName = fragBuilder->getMangledFunctionName("glassHeightConsiderSeed");
  fragBuilder->addFunction(
      "void " + considerName +
      "(vec4 candidate, vec2 fieldPixel, vec2 fieldSize, vec2 fieldOrigin,\n"
      "    vec2 pixelToLayer, inout vec4 best, inout float bestDistanceSquared) {\n"
      "  if (candidate.r + candidate.g + candidate.b + candidate.a <= 0.0) {\n"
      "    return;\n"
      "  }\n"
      "  vec2 candidatePixel = vec2(" +
      unpack16Name + "(candidate.rg), " + unpack16Name +
      "(candidate.ba)) * fieldSize + fieldOrigin;\n"
      "  vec2 deltaLayer = (candidatePixel - fieldPixel) * pixelToLayer;\n"
      "  float distanceSquared = dot(deltaLayer, deltaLayer);\n"
      "  if (distanceSquared < bestDistanceSquared - 0.0000001) {\n"
      "    bestDistanceSquared = distanceSquared;\n"
      "    best = candidate;\n"
      "  }\n"
      "}\n");

  auto emitSample = [&](size_t childIndex, std::string& variableName,
                        const std::string& offsetExpression) {
    emitChild(
        childIndex, &variableName, args, [uniforms, offsetExpression](std::string_view coord) {
          return "(" + std::string(coord) + " + " + offsetExpression + " * " + uniforms.step + ")";
        });
  };
  auto emitCandidate = [&](size_t childIndex, const char* name, const char* offsetExpression) {
    std::string sample = std::string("glassHeightJump") + name;
    emitSample(childIndex, sample, std::string("vec2(") + offsetExpression + ")");
    fragBuilder->codeAppendf("%s(%s, fieldPixel, %s, %s, %s, bestSeed, bestDistanceSquared);",
                             considerName.c_str(), sample.c_str(), uniforms.size.c_str(),
                             uniforms.origin.c_str(), uniforms.pixelToLayer.c_str());
  };

  fragBuilder->codeAppendf("vec2 fieldPixel = %s + %s;", coordName.c_str(),
                           uniforms.origin.c_str());
  fragBuilder->codeAppend("vec4 bestSeed = vec4(0.0);");
  fragBuilder->codeAppend("float bestDistanceSquared = 1e20;");
  emitCandidate(0, "Center", "0.0, 0.0");
  emitCandidate(1, "Left", "-1.0, 0.0");
  emitCandidate(2, "Right", "1.0, 0.0");
  emitCandidate(3, "Up", "0.0, -1.0");
  emitCandidate(4, "Down", "0.0, 1.0");
  emitCandidate(5, "LeftUp", "-1.0, -1.0");
  emitCandidate(6, "RightUp", "1.0, -1.0");
  emitCandidate(7, "LeftDown", "-1.0, 1.0");
  emitCandidate(8, "RightDown", "1.0, 1.0");
  fragBuilder->codeAppendf("%s = bestSeed;", args.outputColor.c_str());
}

void GlassHeightFieldJumpFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  auto texelStep = GetChildTexelStep(childProcessor(0));
  SetFieldUniforms(params, texelStep * params.jumpStep, fragmentUniformData);
}

class GlassHeightFieldResolveFragmentProcessor : public FragmentProcessor {
 public:
  GlassHeightFieldResolveFragmentProcessor(PlacementPtr<FragmentProcessor> seeds,
                                           PlacementPtr<FragmentProcessor> coverage,
                                           const GlassHeightFieldProcessorParams& params)
      : FragmentProcessor(ClassID()), coordTransform(Matrix::I()), params(params) {
    addCoordTransform(&coordTransform);
    if (params.distanceOnly) {
      registerChildProcessor(std::move(seeds));
    }
    registerChildProcessor(std::move(coverage));
  }

  std::string name() const override {
    return "GlassHeightFieldResolveFragmentProcessor";
  }

  void emitCode(EmitArgs& args) const override;

  void onComputeProcessorKey(BytesKey* key) const override {
    key->write(static_cast<uint32_t>(params.distanceOnly));
  }

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  void onSetData(UniformData*, UniformData* fragmentUniformData) const override;

 private:
  CoordTransform coordTransform;
  GlassHeightFieldProcessorParams params = {};
};

void GlassHeightFieldResolveFragmentProcessor::emitCode(EmitArgs& args) const {
  auto* fragBuilder = args.fragBuilder;
  if (!params.distanceOnly) {
    auto pack24Name = fragBuilder->getMangledFunctionName("glassHeightPack24");
    EmitPack24(fragBuilder, pack24Name);
    std::string coverageSample = "glassHeightResolvedCoverage";
    emitChild(0, &coverageSample, args);
    fragBuilder->codeAppendf("%s = vec4(%s(%s.a), 1.0);", args.outputColor.c_str(),
                             pack24Name.c_str(), coverageSample.c_str());
    return;
  }
  auto uniforms = AddFieldUniforms(args.uniformHandler);
  auto distanceRange = args.uniformHandler->addUniform("GlassDistanceRange", UniformFormat::Float,
                                                       ShaderStage::Fragment);
  auto coordName = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  auto unpack16Name = fragBuilder->getMangledFunctionName("glassHeightUnpack16");
  EmitUnpack16(fragBuilder, unpack16Name);

  std::string seedSample = "glassHeightResolvedSeed";
  emitChild(0, &seedSample, args);
  std::string coverageSample = "glassHeightResolvedCoverage";
  emitChild(1, &coverageSample, args);

  fragBuilder->codeAppendf("vec2 fieldPixel = %s + %s;", coordName.c_str(),
                           uniforms.origin.c_str());
  fragBuilder->codeAppendf("float coverage = %s.a;", coverageSample.c_str());
  fragBuilder->codeAppendf("bool validSeed = %s.r + %s.g + %s.b + %s.a > 0.0;", seedSample.c_str(),
                           seedSample.c_str(), seedSample.c_str(), seedSample.c_str());
  fragBuilder->codeAppendf("vec2 boundaryPixel = vec2(%s(%s.rg), %s(%s.ba)) * %s + %s;",
                           unpack16Name.c_str(), seedSample.c_str(), unpack16Name.c_str(),
                           seedSample.c_str(), uniforms.size.c_str(), uniforms.origin.c_str());
  fragBuilder->codeAppendf("float distanceLayer = length((boundaryPixel - fieldPixel) * %s);",
                           uniforms.pixelToLayer.c_str());
  fragBuilder->codeAppend(
      "float signedDistance = coverage >= 0.5 ? distanceLayer : -distanceLayer;");
  fragBuilder->codeAppend("if (!validSeed) {");
  fragBuilder->codeAppend("  signedDistance = coverage >= 0.5 ? 100000.0 : -100000.0;");
  fragBuilder->codeAppend("}");
  // Keep a linear distance interval wider than the bevel and a bilinear footprint. Clamping the
  // optical ramp here loses sub-texel distances and creates coarse refraction steps on diagonals.
  fragBuilder->codeAppendf(
      "float distanceValue = clamp(0.5 + signedDistance / (2.0 * %s),"
      " 0.0, 1.0);",
      distanceRange.c_str());
  fragBuilder->codeAppendf("%s = vec4(0.0, 0.0, 0.0, distanceValue);", args.outputColor.c_str());
}

void GlassHeightFieldResolveFragmentProcessor::onSetData(UniformData*,
                                                         UniformData* fragmentUniformData) const {
  if (!params.distanceOnly) {
    return;
  }
  auto texelStep = GetChildTexelStep(childProcessor(0));
  SetFieldUniforms(params, texelStep, fragmentUniformData);
  fragmentUniformData->setData("GlassDistanceRange", params.distanceRangeLayerPixels);
}

}  // namespace

PlacementPtr<FragmentProcessor> MakeGlassHeightFieldSeedProcessor(
    BlockAllocator* allocator, std::array<PlacementPtr<FragmentProcessor>, 9> coverage,
    const GlassHeightFieldProcessorParams& params) {
  if (allocator == nullptr) {
    return nullptr;
  }
  for (const auto& child : coverage) {
    if (child == nullptr) {
      return nullptr;
    }
  }
  return allocator->make<GlassHeightFieldSeedFragmentProcessor>(std::move(coverage), params);
}

PlacementPtr<FragmentProcessor> MakeGlassHeightFieldJumpProcessor(
    BlockAllocator* allocator, std::array<PlacementPtr<FragmentProcessor>, 9> seeds,
    const GlassHeightFieldProcessorParams& params) {
  if (allocator == nullptr || params.jumpStep < 1.0f) {
    return nullptr;
  }
  for (const auto& child : seeds) {
    if (child == nullptr) {
      return nullptr;
    }
  }
  return allocator->make<GlassHeightFieldJumpFragmentProcessor>(std::move(seeds), params);
}

PlacementPtr<FragmentProcessor> MakeGlassHeightFieldResolveProcessor(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> seeds,
    PlacementPtr<FragmentProcessor> coverage, const GlassHeightFieldProcessorParams& params) {
  if (allocator == nullptr || (params.distanceOnly && seeds == nullptr) || coverage == nullptr) {
    return nullptr;
  }
  return allocator->make<GlassHeightFieldResolveFragmentProcessor>(std::move(seeds),
                                                                   std::move(coverage), params);
}

}  // namespace tgfx
