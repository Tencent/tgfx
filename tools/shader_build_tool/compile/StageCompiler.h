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
#include <map>
#include <string>
#include <vector>
#include "compile/ShaderStage.h"

namespace tgfx {

// The compile sublayer of the tool. StageCompiler owns every cache of compiled stages for one
// build and is the only place that calls the compiler primitives, so a stage is compiled exactly
// once per run however many consumers it has. Each primitive lives in its own module:
//
//                  cli
//                   |
//           StageCompiler (this layer)
//     /        |           |             \            \
//  GlslCompiler MslTranslator HlslTranslator WgslTranslator SpirvCanonicalizer
//
// Every module above sits inside compile/, below the vendors it wraps.

/// A compiled SPIR-V stage: spirv holds the module words on success, error names the failure.
struct SpirvStage {
  bool success = false;
  std::vector<uint32_t> spirv;
  std::string error;
};

/// A translated text stage (WGSL): text holds the translation on success, error names the
/// failure.
struct TextStage {
  bool success = false;
  std::string text;
  std::string error;
};

/// Owns the reuse of compiled stages of one build. Every expensive compilation (GLSL to SPIR-V,
/// GLSL to WGSL, SPIR-V to MSL, SPIR-V to HLSL) is looked up by a key built from everything that
/// feeds it: the exact text the compiler receives, the stage, and the compiler options. The reuse
/// spans one run only, which is where the repeats are: a vertex permutation shared by many
/// fragment variants, and one module translated for several consumers. Failures are remembered
/// for this run too, so a stage that cannot compile is attempted once.
class StageCompiler {
 public:
  StageCompiler() = default;

  /// Compiles one GLSL stage to SPIR-V, reusing a previous compilation of the same inputs.
  const SpirvStage& compileSpirv(const std::string& source, ShaderStageType stage,
                                 const std::string& shaderName, uint32_t variantIndex);

  /// Translates GLSL to WGSL, reusing a previous translation of the same inputs.
  const TextStage& compileWgsl(const std::string& source, ShaderStageType stage,
                               const std::string& shaderName, uint32_t variantIndex);

  /// Translates SPIR-V to MSL, reusing a previous translation of the same module: the emitters
  /// share one vertex module across many fragment variants, so the translation repeats within a
  /// run exactly like the compiles above.
  const TextStage& translateMSL(const std::vector<uint32_t>& spirv, ShaderStageType stage);

  /// Translates SPIR-V to HLSL, reusing a previous translation of the same module under the same
  /// sharing rule as translateMSL.
  const TextStage& translateHLSL(const std::vector<uint32_t>& spirv, ShaderStageType stage);

 private:
  std::map<std::string, SpirvStage> spirvCache;
  std::map<std::string, TextStage> wgslCache;
  std::map<std::string, TextStage> mslCache;
  std::map<std::string, TextStage> hlslCache;
};

}  // namespace tgfx
