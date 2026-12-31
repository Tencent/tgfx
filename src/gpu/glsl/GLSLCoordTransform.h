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

// Emits GLSL code that insets the already-declared minName and maxName variables toward their
// center in place.
void EmitInsetSubset(ShaderBuilder* builder, const char* minName, const char* maxName,
                     const std::string& insetExpression);

// Sets the subset matrix and texture transform uniforms for the strict subset of the given index.
void SetStrictSubsetData(UniformData* uniformData, const CoordTransform* coordTransform, int index);

// Emits the vertex code for the strict subset of the given index and returns the fragment varying.
std::string EmitStrictSubset(GeometryProcessor::EmitArgs& args, const std::string& subsetName,
                             const CoordTransform* coordTransform, int index);
}  // namespace tgfx
