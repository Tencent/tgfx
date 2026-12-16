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

#include "GlassHeightFieldBlurFragmentProcessor.h"

namespace tgfx {
namespace {

std::string TentOffsetCoordFunc(std::string_view coord) {
  return "(" + std::string(coord) + " + offset * offsetValue)";
}

}  // namespace

PlacementPtr<FragmentProcessor> GlassHeightFieldBlurFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> source, float radius,
    GlassHeightFieldBlurDirection direction, int maxRadius) {
  if (allocator == nullptr || source == nullptr || !(radius > 0.0f) || maxRadius < 1) {
    return nullptr;
  }
  return allocator->make<GlassHeightFieldBlurFragmentProcessor>(std::move(source), radius,
                                                                direction, maxRadius);
}

GlassHeightFieldBlurFragmentProcessor::GlassHeightFieldBlurFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, float radius, GlassHeightFieldBlurDirection direction,
    int maxRadius)
    : FragmentProcessor(ClassID()), radius(radius), direction(direction), maxRadius(maxRadius) {
  registerChildProcessor(std::move(source));
}

void GlassHeightFieldBlurFragmentProcessor::onComputeProcessorKey(BytesKey* key) const {
  key->write(maxRadius);
}

void GlassHeightFieldBlurFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto radiusName = args.uniformHandler->addUniform("GlassHeightBlurRadius", UniformFormat::Float,
                                                    ShaderStage::Fragment);
  auto stepName = args.uniformHandler->addUniform("GlassHeightBlurStep", UniformFormat::Float2,
                                                  ShaderStage::Fragment);
  fragBuilder->codeAppendf("vec2 offset = %s;", stepName.c_str());
  fragBuilder->codeAppendf("float radius = %s;", radiusName.c_str());
  fragBuilder->codeAppend("const vec3 UNPACK24 = vec3(1.0, 1.0/255.0, 1.0/65025.0);");
  fragBuilder->codeAppend("float heightSum = 0.0;");
  fragBuilder->codeAppend("float bevel = 0.0;");
  fragBuilder->codeAppend("float total = 0.0;");
  fragBuilder->codeAppend("int k = 1;");
  fragBuilder->codeAppend("float s = 1.0;");
  fragBuilder->codeAppendf("for (int j = 0; j <= %d; ++j) {", maxRadius);
  fragBuilder->codeAppend("float offsetValue;");
  fragBuilder->codeAppend("float weight;");
  fragBuilder->codeAppend("if (j == 0) {");
  fragBuilder->codeAppend("  offsetValue = 0.0;");
  fragBuilder->codeAppend("  weight = radius;");
  fragBuilder->codeAppend("} else {");
  fragBuilder->codeAppend("  float w1 = max(0.0, radius - float(k));");
  fragBuilder->codeAppend("  float w2 = max(0.0, radius - float(k + 1));");
  fragBuilder->codeAppend("  weight = w1 + w2;");
  fragBuilder->codeAppend("  offsetValue = (weight > 0.0) ? s * (float(k) + w2 / weight) : 0.0;");
  fragBuilder->codeAppend("}");
  fragBuilder->codeAppend("if (weight <= 0.0) { break; }");
  fragBuilder->codeAppend("total += weight;");
  std::string sample = "heightBlurSample";
  emitChild(0, &sample, args, TentOffsetCoordFunc);
  fragBuilder->codeAppendf("heightSum += dot(%s.rgb, UNPACK24) * weight;", sample.c_str());
  fragBuilder->codeAppendf("if (j == 0) { bevel = %s.a; }", sample.c_str());
  fragBuilder->codeAppend("if (j > 0) {");
  fragBuilder->codeAppend("  if (s < 0.0) { k += 2; }");
  fragBuilder->codeAppend("  s = -s;");
  fragBuilder->codeAppend("}");
  fragBuilder->codeAppend("}");
  fragBuilder->codeAppend("heightSum /= max(total, 0.000001);");
  fragBuilder->codeAppend("float height = clamp(heightSum, 0.0, 1.0 - 1.0/16581375.0);");
  fragBuilder->codeAppend("vec3 encoded = fract(vec3(1.0, 255.0, 65025.0) * height);");
  fragBuilder->codeAppend("encoded.x -= encoded.y / 255.0;");
  fragBuilder->codeAppend("encoded.y -= encoded.z / 255.0;");
  fragBuilder->codeAppendf("%s = vec4(encoded, clamp(bevel, 0.0, 1.0));", args.outputColor.c_str());
}

void GlassHeightFieldBlurFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  auto processor = childProcessor(0);
  Point stepVectors[] = {{0.0f, 0.0f}, {1.0f, 0.0f}};
  if (direction == GlassHeightFieldBlurDirection::Vertical) {
    stepVectors[1] = {0.0f, 1.0f};
  }
  DEBUG_ASSERT(processor->numCoordTransforms() == 1);
  auto matrix = processor->coordTransform(0)->getTotalMatrix();
  matrix.mapPoints(stepVectors, 2);
  auto step = stepVectors[1] - stepVectors[0];
  float stepData[2] = {step.x, step.y};
  fragmentUniformData->setData("GlassHeightBlurRadius", radius);
  fragmentUniformData->setData("GlassHeightBlurStep", stepData);
}

}  // namespace tgfx
