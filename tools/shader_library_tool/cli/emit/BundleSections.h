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
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include <vector>
#include "cli/catalog/OperatorSignature.h"
#include "cli/emit/LibrarySection.h"

namespace tgfx {

class StageCompiler;

/// Collects the catalog and builds one section per requested language, in the order the runtime
/// reads them (GLSL, MSL, WGSL, HLSL, SPIR-V). The GLSL catalog remains the translation input even
/// when its section is not requested. Every entry must carry text: an empty one would let the
/// runtime assemble a call the driver can never resolve. The warnings it collects name the pruned
/// helpers and a GLSL section built without a compiler; a caller that does not render them passes
/// nullptr.
bool BuildLibrarySections(const std::string& shaderDir, StageCompiler* compiler, uint32_t targets,
                          bool strict, std::vector<LibrarySection>* sections,
                          std::vector<OperatorSignature>* signatures, std::string* error,
                          std::vector<std::string>* warnings, const std::string& checkFile = {});

}  // namespace tgfx
