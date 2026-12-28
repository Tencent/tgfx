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

#include "GLSLCoordTransform.h"

namespace tgfx {
std::string GetTextureCoordExpression(FragmentProcessor::EmitArgs& args,
                                      const FragmentProcessor::TransformedCoord& transformedCoord,
                                      bool applyCoordFunc) {
  auto coordName = args.fragBuilder->emitPerspTextCoord(transformedCoord);
  if (applyCoordFunc && args.coordFunc) {
    coordName = args.coordFunc(coordName);
  }
  if (!transformedCoord.subset.empty()) {
    coordName = "clamp(" + coordName + ", " + transformedCoord.subset + ".xy, " +
                transformedCoord.subset + ".zw)";
  }
  return coordName;
}
}  // namespace tgfx
