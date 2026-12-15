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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/glsl/processors/GLSLNoiseCompositeFragmentProcessor.h"
#include "gpu/glsl/GLSLBlend.h"

namespace tgfx {

PlacementPtr<NoiseCompositeFragmentProcessor> NoiseCompositeFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> source,
    PlacementPtr<FragmentProcessor> noise, BlendMode blendMode) {
  if (allocator == nullptr || source == nullptr || noise == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLNoiseCompositeFragmentProcessor>(std::move(source), std::move(noise),
                                                              blendMode);
}

GLSLNoiseCompositeFragmentProcessor::GLSLNoiseCompositeFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, PlacementPtr<FragmentProcessor> noise,
    BlendMode blendMode)
    : NoiseCompositeFragmentProcessor(std::move(source), std::move(noise), blendMode) {
}

void GLSLNoiseCompositeFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  const std::string coverage = "vec4(1.0)";
  std::string childInput = "noiseCompositeInput";
  fragBuilder->codeAppendf("vec4 %s = vec4(%s.rgb, 1.0);", childInput.c_str(),
                           args.inputColor.c_str());
  std::string sourceColor = "noiseCompositeSource";
  std::string noiseColor = "noiseCompositeOverlay";
  emitChild(0, childInput, &sourceColor, args);
  emitChild(1, childInput, &noiseColor, args);

  std::string clippedColor = "noiseCompositeClipped";
  fragBuilder->codeAppendf("// Compose Xfer Mode: SrcIn\n");
  fragBuilder->codeAppendf("vec4 %s;", clippedColor.c_str());
  fragBuilder->codeAppend("{");
  AppendMode(fragBuilder, noiseColor, coverage, sourceColor, clippedColor, BlendMode::SrcIn,
             false);
  fragBuilder->codeAppend("}");
  if (blendMode == BlendMode::Src) {
    fragBuilder->codeAppendf("%s = %s * %s.a;", args.outputColor.c_str(), clippedColor.c_str(),
                             args.inputColor.c_str());
    return;
  }

  fragBuilder->codeAppendf("// Compose Xfer Mode: %s\n", BlendModeName(blendMode));
  fragBuilder->codeAppend("{");
  AppendMode(fragBuilder, clippedColor, coverage, sourceColor, args.outputColor, blendMode, false);
  fragBuilder->codeAppend("}");
  fragBuilder->codeAppendf("%s *= %s.a;", args.outputColor.c_str(), args.inputColor.c_str());
}

}  // namespace tgfx
