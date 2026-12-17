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

#include "gpu/glsl/processors/GLSLNoiseOverlayFragmentProcessor.h"
#include "gpu/glsl/GLSLBlend.h"

namespace tgfx {

PlacementPtr<NoiseOverlayFragmentProcessor> NoiseOverlayFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> noise,
    const NoiseOverlayParams& params, PMColor firstColor, PMColor secondColor) {
  if (allocator == nullptr || noise == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLNoiseOverlayFragmentProcessor>(allocator, std::move(noise), params,
                                                            firstColor, secondColor);
}

GLSLNoiseOverlayFragmentProcessor::GLSLNoiseOverlayFragmentProcessor(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> noise,
    const NoiseOverlayParams& params, PMColor firstColor, PMColor secondColor)
    : NoiseOverlayFragmentProcessor(allocator, std::move(noise), params, firstColor, secondColor) {
}

std::string GLSLNoiseOverlayFragmentProcessor::EmitBandMask(EmitArgs& args,
                                                            const std::string& lumaColor,
                                                            const std::string& prefix,
                                                            size_t upperIndex, bool hasLower,
                                                            size_t lowerIndex) const {
  auto fragBuilder = args.fragBuilder;
  std::string upperColor = prefix + "UpperMask";
  emitChild(upperIndex, lumaColor, &upperColor, args);

  std::string lowerColor;
  if (hasLower) {
    lowerColor = prefix + "LowerMask";
    emitChild(lowerIndex, lumaColor, &lowerColor, args);
  } else {
    lowerColor = prefix + "OpaqueMask";
    fragBuilder->codeAppendf("vec4 %s = vec4(0.0, 0.0, 0.0, 1.0);", lowerColor.c_str());
  }

  std::string maskColor = prefix + "BandMask";
  fragBuilder->codeAppendf("vec4 %s;", maskColor.c_str());
  fragBuilder->codeAppend("{");
  AppendMode(fragBuilder, upperColor, "vec4(1.0)", lowerColor, maskColor, BlendMode::DstOut, false);
  fragBuilder->codeAppend("}");
  return maskColor;
}

void GLSLNoiseOverlayFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  const std::string coverage = "vec4(1.0)";

  std::string noiseColor = "noiseSample";
  emitChild(noiseIndex, &noiseColor, args, args.coordFunc);
  std::string lumaColor = "noiseLuma";
  emitChild(lumaIndex, noiseColor, &lumaColor, args);

  auto darkMask = EmitBandMask(args, lumaColor, "noiseDark", upperDarkIndex,
                               params.darkLowerThreshold > 0.0f, lowerDarkIndex);
  if (params.mode == NoiseOverlayMode::Mono) {
    // The legacy mask BlendShader receives the parent's alpha and applies it before color fill.
    fragBuilder->codeAppendf("%s *= %s.a;", darkMask.c_str(), args.inputColor.c_str());
    std::string fillColor = "noiseFill";
    emitChild(firstColorIndex, &fillColor, args);
    fragBuilder->codeAppend("{");
    AppendMode(fragBuilder, fillColor, coverage, darkMask, args.outputColor, BlendMode::SrcIn,
               false);
    fragBuilder->codeAppend("}");
    return;
  }

  if (params.mode == NoiseOverlayMode::Duo) {
    auto brightMask = EmitBandMask(args, lumaColor, "noiseBright", upperBrightIndex,
                                   params.brightLowerThreshold > 0.0f, lowerBrightIndex);
    std::string firstFill = "noiseFirstFill";
    std::string secondFill = "noiseSecondFill";
    emitChild(firstColorIndex, &firstFill, args);
    emitChild(secondColorIndex, &secondFill, args);
    std::string darkOverlay = "noiseDarkOverlay";
    std::string brightOverlay = "noiseBrightOverlay";
    fragBuilder->codeAppendf("vec4 %s;", darkOverlay.c_str());
    fragBuilder->codeAppendf("vec4 %s;", brightOverlay.c_str());
    fragBuilder->codeAppend("{");
    AppendMode(fragBuilder, firstFill, coverage, darkMask, darkOverlay, BlendMode::SrcIn, false);
    fragBuilder->codeAppend("}");
    fragBuilder->codeAppend("{");
    AppendMode(fragBuilder, secondFill, coverage, brightMask, brightOverlay, BlendMode::SrcIn,
               false);
    fragBuilder->codeAppend("}");
    fragBuilder->codeAppend("{");
    AppendMode(fragBuilder, brightOverlay, coverage, darkOverlay, args.outputColor,
               BlendMode::SrcOver, false);
    fragBuilder->codeAppend("}");
    fragBuilder->codeAppendf("%s *= %s.a;", args.outputColor.c_str(), args.inputColor.c_str());
    return;
  }

  std::string contrastColor = "noiseContrast";
  emitChild(contrastIndex, noiseColor, &contrastColor, args);
  std::string maskedColor = "noiseMasked";
  fragBuilder->codeAppendf("vec4 %s;", maskedColor.c_str());
  fragBuilder->codeAppend("{");
  AppendMode(fragBuilder, darkMask, coverage, contrastColor, maskedColor, BlendMode::DstIn, false);
  fragBuilder->codeAppend("}");
  fragBuilder->codeAppendf("%s *= %s.a;", maskedColor.c_str(), args.inputColor.c_str());
  emitChild(alphaScaleIndex, maskedColor, args);
}

}  // namespace tgfx
