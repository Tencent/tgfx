/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file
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
#include <map>
#include <string>
#include <vector>
#include "compile/ShaderStage.h"

namespace tgfx {

/// A compiled SPIR-V stage: spirv holds the module words on success, error names the failure.
struct SpirvStage {
  bool success = false;
  std::vector<uint32_t> spirv;
  std::string error;
};

/// Shares GLSL compilation results, including diagnostics, within one catalog build.
class StageCompiler {
 public:
  StageCompiler() = default;

  /// Compiles one GLSL stage to SPIR-V, reusing a previous compilation of the same inputs.
  const SpirvStage& compileSpirv(const std::string& source, ShaderStageType stage,
                                 const std::string& shaderName, uint32_t variantIndex);

 private:
  std::map<std::string, SpirvStage> spirvCache;
};

}  // namespace tgfx
