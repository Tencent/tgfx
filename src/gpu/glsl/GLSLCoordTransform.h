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

#pragma once

#include "gpu/CoordTransform.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {
inline std::string EmitTextureCoord(FragmentProcessor::EmitArgs& args,
                                    const TextureCoordTransform& coordTransform,
                                    bool applyCoordFunc) {
  auto fragBuilder = args.fragBuilder;
  const auto& transformedCoord = (*args.transformedCoords)[0];
  auto coordName = fragBuilder->emitPerspTextCoord(transformedCoord);
  if (applyCoordFunc && args.coordFunc) {
    coordName = args.coordFunc(coordName);
  }
  std::string subsetName;
  if (coordTransform.needsSubset()) {
    subsetName =
        args.uniformHandler->addUniform("Subset", UniformFormat::Float4, ShaderStage::Fragment);
  }
  if (transformedCoord.subset.empty()) {
    fragBuilder->codeAppendf("highp vec2 finalCoord = %s;", coordName.c_str());
  } else {
    fragBuilder->codeAppendf("highp vec2 finalCoord = clamp(%s, %s.xy, %s.zw);", coordName.c_str(),
                             transformedCoord.subset.c_str(), transformedCoord.subset.c_str());
  }
  if (!subsetName.empty()) {
    fragBuilder->codeAppendf("finalCoord = clamp(finalCoord, %s.xy, %s.zw);", subsetName.c_str(),
                             subsetName.c_str());
  }
  return "finalCoord";
}

inline std::string EmitAlphaCoord(FragmentProcessor::EmitArgs& args,
                                  const std::string& finalCoordName) {
  auto alphaStartName =
      args.uniformHandler->addUniform("AlphaStart", UniformFormat::Float2, ShaderStage::Fragment);
  args.fragBuilder->codeAppendf("highp vec2 alphaVertexColor = %s + %s;", finalCoordName.c_str(),
                                alphaStartName.c_str());
  return "alphaVertexColor";
}
}  // namespace tgfx
