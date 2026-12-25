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

#include "compile/GlslCompiler.h"
#include <string>
#include <vector>
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
#include <shaderc/shaderc.hpp>
#endif

namespace tgfx {

#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR

std::string PreprocessGLSL(const std::string& source, ShaderStageType stage, std::string* error) {
  shaderc::Compiler compiler;
  shaderc::CompileOptions options;
  auto shaderKind =
      (stage == ShaderStageType::Vertex) ? shaderc_vertex_shader : shaderc_fragment_shader;
  auto preprocessed = compiler.PreprocessGlsl(source, shaderKind, "shader", options);
  if (preprocessed.GetCompilationStatus() != shaderc_compilation_status_success) {
    *error = preprocessed.GetErrorMessage();
    return {};
  }
  std::string result{preprocessed.cbegin(), preprocessed.cend()};
  // The #line directives can sit between a layout qualifier and its declaration, which breaks
  // the line-oriented rewrites that consume this text. Walking the lines drops every directive
  // line while keeping the newline that ends it.
  std::string cleaned = {};
  cleaned.reserve(result.size());
  size_t lineStart = 0;
  while (lineStart < result.size()) {
    const size_t newline = result.find('\n', lineStart);
    const size_t lineEnd = newline == std::string::npos ? result.size() : newline;
    size_t position = lineStart;
    while (position < lineEnd && (result[position] == ' ' || result[position] == '\t')) {
      ++position;
    }
    bool directive = false;
    if (position < lineEnd && result[position] == '#') {
      ++position;
      while (position < lineEnd && (result[position] == ' ' || result[position] == '\t')) {
        ++position;
      }
      directive = result.compare(position, 4, "line") == 0;
    }
    if (!directive) {
      cleaned.append(result, lineStart, lineEnd - lineStart);
    }
    if (newline == std::string::npos) {
      break;
    }
    cleaned += '\n';
    lineStart = newline + 1;
  }
  return cleaned;
}

namespace {

// The SPIR-V environment every translated section is compiled for. SPIRV-Cross takes one target
// version for every language, and a linked Vulkan module has to load on a 1.0 device, so a higher
// version here would let a translation rely on what such a driver rejects.
constexpr auto SPIRV_TARGET_ENV = shaderc_env_version_vulkan_1_0;

// One GLSL to SPIR-V compile with the options every translated section shares: zero optimization
// (every section slices the module by function) and the Vulkan 1.0 target a 1.0 device accepts.
// Returns the words, or an empty vector with the compiler's raw diagnostic.
std::vector<uint32_t> CompileGLSLToSPIRV(const std::string& source, ShaderStageType stage,
                                         const std::string& filename, std::string* diagnostic,
                                         bool autoMap = false) {
  shaderc::Compiler compiler;
  shaderc::CompileOptions options;
  if (autoMap) {
    options.SetAutoBindUniforms(true);
    options.SetAutoMapLocations(true);
  }
  options.SetOptimizationLevel(shaderc_optimization_level_zero);
  options.SetTargetEnvironment(shaderc_target_env_vulkan, SPIRV_TARGET_ENV);
  auto shaderKind =
      (stage == ShaderStageType::Vertex) ? shaderc_vertex_shader : shaderc_fragment_shader;
  auto spvResult = compiler.CompileGlslToSpv(source, shaderKind, filename.c_str(), "main", options);
  if (spvResult.GetCompilationStatus() != shaderc_compilation_status_success) {
    *diagnostic = spvResult.GetErrorMessage();
    return {};
  }
  return {spvResult.cbegin(), spvResult.cend()};
}

}  // namespace

std::vector<uint32_t> CompileProgramStage(const std::string& source, ShaderStageType stage,
                                          const std::string& filename, std::string* error) {
  return CompileGLSLToSPIRV(source, stage, filename, error, true);
}

std::vector<uint32_t> CompileGLSL(const std::string& source, ShaderStageType stage,
                                  const std::string& shaderName, uint32_t variantIndex,
                                  std::string* error) {
  std::string diagnostic = {};
  auto words = CompileGLSLToSPIRV(
      source, stage, shaderName + "_variant_" + std::to_string(variantIndex), &diagnostic);
  if (words.empty()) {
    *error = "[" + shaderName + " variant " + std::to_string(variantIndex) + "] " + diagnostic;
    return {};
  }
  return words;
}

#else  // TGFX_SHADER_TOOL_HAS_TRANSLATOR

// A build that packs the GLSL section alone links no translator. The entry points still exist so
// the rest of the tool compiles; they fail loudly if an invocation asks for a translated section.
std::string PreprocessGLSL(const std::string& source, ShaderStageType stage, std::string* error) {
  (void)source;
  (void)stage;
  *error = "GLSL preprocessing is unavailable: this build links no shader translator";
  return {};
}

std::vector<uint32_t> CompileGLSL(const std::string& source, ShaderStageType stage,
                                  const std::string& shaderName, uint32_t variantIndex,
                                  std::string* error) {
  (void)source;
  (void)stage;
  *error = "[" + shaderName + " variant " + std::to_string(variantIndex) +
           "] GLSL compilation is unavailable: this build links no shader translator";
  return {};
}

#endif  // TGFX_SHADER_TOOL_HAS_TRANSLATOR

}  // namespace tgfx
