/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "compile/ShaderStage.h"

namespace tgfx {

/// Runs the standard GLSL preprocessor (shaderc) over the source: macros are expanded, every
/// conditional block is resolved, comments are dropped, and the #line directives it emits are
/// removed. #version, #extension and #pragma lines are kept. Returns an empty string and sets
/// error on failure.
std::string PreprocessGLSL(const std::string& source, ShaderStageType stage, std::string* error);

/// Compiles GLSL source (already with #defines prepended) to SPIR-V using shaderc at zero
/// optimization: every translated section slices the module by function, so the optimizer runs on
/// the slices. The file name shaderc reports is built from the shader name and the variant index.
/// Returns an empty vector and sets error on failure.
std::vector<uint32_t> CompileGLSL(const std::string& source, ShaderStageType stage,
                                  const std::string& shaderName, uint32_t variantIndex,
                                  std::string* error);

/// The one GLSL to SPIR-V compile every translated section shares: zero optimization and the
/// Vulkan 1.0 target the runtime validates against. The caller supplies the file name the
/// diagnostics report. Returns the module words, or an empty vector with the compiler's raw
/// diagnostic in *diagnostic.
std::vector<uint32_t> CompileGLSLToSPIRV(const std::string& source, ShaderStageType stage,
                                         const std::string& filename, std::string* diagnostic);

}  // namespace tgfx
