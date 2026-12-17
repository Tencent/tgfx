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

#include "gpu/glsl/processors/GLSLOverlayCompositeFragmentProcessor.h"
#include "gpu/glsl/GLSLBlend.h"

namespace tgfx {

PlacementPtr<OverlayCompositeFragmentProcessor> OverlayCompositeFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> source,
    PlacementPtr<FragmentProcessor> overlay, BlendMode blendMode,
    const CoordTransform* outerTransform) {
  if (allocator == nullptr || source == nullptr || overlay == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLOverlayCompositeFragmentProcessor>(
      std::move(source), std::move(overlay), blendMode, outerTransform);
}

GLSLOverlayCompositeFragmentProcessor::GLSLOverlayCompositeFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, PlacementPtr<FragmentProcessor> overlay,
    BlendMode blendMode, const CoordTransform* outerTransform)
    : OverlayCompositeFragmentProcessor(std::move(source), std::move(overlay), blendMode,
                                        outerTransform) {
}

void GLSLOverlayCompositeFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  const std::string coverage = "vec4(1.0)";
  std::string childInput = "overlayCompositeInput";
  fragBuilder->codeAppendf("vec4 %s = vec4(%s.rgb, 1.0);", childInput.c_str(),
                           args.inputColor.c_str());
  std::string sourceColor = "overlayCompositeSource";
  std::string overlayColor = "overlayCompositeOverlay";
  if (numCoordTransforms() > 0) {
    auto outerCoord = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
    std::string sourceCoordName = "overlayCompositeSourceCoord";
    if (args.coordFunc) {
      fragBuilder->codeAppendf("highp vec2 %s = %s;", sourceCoordName.c_str(),
                               args.coordFunc(outerCoord).c_str());
    } else {
      fragBuilder->codeAppendf("highp vec2 %s = %s;", sourceCoordName.c_str(), outerCoord.c_str());
    }
    auto overlayMatrixName = args.uniformHandler->addUniform(
        "OverlayCompositeOverlayMatrix", UniformFormat::Float3x3, ShaderStage::Fragment);
    std::string overlayCoordName = "overlayCompositeOverlayCoord";
    fragBuilder->codeAppendf("highp vec2 %s = (%s * vec3(%s, 1.0)).xy;", overlayCoordName.c_str(),
                             overlayMatrixName.c_str(), sourceCoordName.c_str());
    auto sourceCoordFunc = [&sourceCoordName](std::string_view) { return sourceCoordName; };
    auto overlayCoordFunc = [&overlayCoordName](std::string_view) { return overlayCoordName; };
    emitChild(0, childInput, &sourceColor, args, sourceCoordFunc);
    emitChild(1, childInput, &overlayColor, args, overlayCoordFunc);
  } else {
    emitChild(0, childInput, &sourceColor, args);
    emitChild(1, childInput, &overlayColor, args);
  }

  std::string clippedColor = "overlayCompositeClipped";
  fragBuilder->codeAppendf("// Compose Xfer Mode: SrcIn\n");
  fragBuilder->codeAppendf("vec4 %s;", clippedColor.c_str());
  fragBuilder->codeAppend("{");
  AppendMode(fragBuilder, overlayColor, coverage, sourceColor, clippedColor, BlendMode::SrcIn,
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

void GLSLOverlayCompositeFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  if (numCoordTransforms() == 0) {
    return;
  }
  auto outerMatrix = coordTransform(0)->getTotalMatrix();
  Matrix inverseOuter = {};
  Matrix overlayFromOuter = Matrix::I();
  if (outerMatrix.invert(&inverseOuter)) {
    const FragmentProcessor* overlayCoordProcessor = nullptr;
    FragmentProcessor::Iter iter(childProcessor(1));
    while (const auto* processor = iter.next()) {
      if (processor->numCoordTransforms() > 0) {
        overlayCoordProcessor = processor;
        break;
      }
    }
    if (overlayCoordProcessor != nullptr) {
      auto overlayMatrix = overlayCoordProcessor->coordTransform(0)->getTotalMatrix();
      overlayFromOuter.setConcat(overlayMatrix, inverseOuter);
    }
  }
  fragmentUniformData->setData("OverlayCompositeOverlayMatrix", overlayFromOuter);
}

}  // namespace tgfx
