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

#include <string>
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/GeometryProcessor.h"

namespace tgfx {
// Returns the texture coordinate expression for a transformed coordinate, applying the optional
// coordFunc and clamping to the strict subset when present. Clamping before tiling keeps border
// handling limited to true out-of-bounds positions.
std::string GetTextureCoordExpression(FragmentProcessor::EmitArgs& args,
                                      const FragmentProcessor::TransformedCoord& transformedCoord,
                                      bool applyCoordFunc);

void SetStrictSubsetData(UniformData* uniformData, const CoordTransform* coordTransform,
                         bool excludeUVMatrix, int index);

std::string EmitStrictSubset(GeometryProcessor::EmitArgs& args, const std::string& subsetName,
                             const std::string& transformUniformName, bool hasPerspective,
                             bool excludeUVMatrix, int index);
}  // namespace tgfx
