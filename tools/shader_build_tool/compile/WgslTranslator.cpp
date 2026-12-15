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

#include "compile/WgslTranslator.h"
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>
#include "compile/GlslCompiler.h"
#include "compile/SpirvCanonicalizer.h"
#include "compile/WebGPUDialect.h"
#ifdef TGFX_SHADER_TOOL_HAS_TINT
#include "src/tint/lang/spirv/reader/reader.h"
#include "src/tint/lang/wgsl/writer/writer.h"
#endif

namespace tgfx {

#ifdef TGFX_SHADER_TOOL_HAS_TINT
namespace {

/// The preprocessed text carries no #line, so a compiler diagnostic's line number points into the
/// assembled source rather than the .inc it came from. Return the named line with its neighbours,
/// annotated, so the reader does not have to count includes by hand.
std::string ExtractSourceContext(const std::string& source, const std::string& diagnostic) {
  long line = -1;
  size_t position = 0;
  while ((position = diagnostic.find(':', position)) != std::string::npos) {
    const size_t digitsStart = position + 1;
    size_t digitsEnd = digitsStart;
    while (digitsEnd < diagnostic.size() &&
           std::isdigit(static_cast<unsigned char>(diagnostic[digitsEnd])) != 0) {
      ++digitsEnd;
    }
    if (digitsEnd > digitsStart && digitsEnd < diagnostic.size() && diagnostic[digitsEnd] == ':') {
      line =
          std::strtol(diagnostic.substr(digitsStart, digitsEnd - digitsStart).c_str(), nullptr, 10);
      break;
    }
    ++position;
  }
  if (line <= 0) {
    return {};
  }
  std::vector<std::string> lines;
  size_t start = 0;
  while (start <= source.size()) {
    const size_t newline = source.find('\n', start);
    lines.push_back(
        source.substr(start, newline == std::string::npos ? std::string::npos : newline - start));
    if (newline == std::string::npos) {
      break;
    }
    start = newline + 1;
  }
  const size_t target = static_cast<size_t>(line) - 1;
  if (target >= lines.size()) {
    return {};
  }
  const size_t first = target > 2 ? target - 2 : 0;
  const size_t last = target + 2 < lines.size() ? target + 2 : lines.size() - 1;
  std::string context;
  for (size_t index = first; index <= last; ++index) {
    context += std::to_string(index + 1) + " | " + lines[index] + "\n";
  }
  return context;
}

std::vector<uint32_t> CompileSPIRVForWGSL(const std::string& source, ShaderStageType stage,
                                          std::string* error) {
  std::string diagnostic = {};
  auto words = CompileGLSLToSPIRV(source, stage, "shader", &diagnostic);
  if (words.empty()) {
    const auto context = ExtractSourceContext(source, diagnostic);
    *error = context.empty() ? diagnostic : diagnostic + "\n" + context;
    return {};
  }
  return words;
}

}  // namespace
#endif

std::string CompileGLSLToWGSL(const std::string& source, ShaderStageType stage,
                              const std::string& shaderName, uint32_t variantIndex,
                              std::string* error) {
  std::string errorPrefix = "[" + shaderName + " variant " + std::to_string(variantIndex) + "] ";
#ifdef TGFX_SHADER_TOOL_HAS_TINT
  std::string compileError;
  // Template shaders wrap conditional sampler declarations in #if blocks; the rewrites of
  // RewriteSamplerLayoutForWGSL must see only the live declarations, or the reassigned binding
  // numbers would leave holes against the reflection's sampler list.
  auto expandedSource = PreprocessGLSL(source, stage, &compileError);
  if (expandedSource.empty()) {
    *error = errorPrefix + "GLSL preprocess: " + compileError;
    return {};
  }
  auto vulkanGLSL = RewriteSamplerLayoutForWGSL(expandedSource);
  auto spirv = CompileSPIRVForWGSL(vulkanGLSL, stage, &compileError);
  if (spirv.empty()) {
    *error = errorPrefix + "GLSL to SPIR-V: " + compileError;
    return {};
  }
  if (!OptimizeForTranslation(&spirv, &compileError)) {
    *error = errorPrefix + "SPIR-V optimize: " + compileError;
    return {};
  }
  // The reader options mirror WebGPUShaderModule::compileShader so the AOT and JIT paths
  // produce equivalent WGSL from the same shader sources.
  tint::spirv::reader::Options readerOptions;
  readerOptions.allow_non_uniform_derivatives = true;
  auto program = tint::spirv::reader::Read(spirv, readerOptions);
  if (!program.IsValid()) {
    std::string diagnostics;
    for (const auto& diag : program.Diagnostics()) {
      diagnostics += " " + diag.message.Plain();
    }
    *error = errorPrefix + "tint SPIR-V reader:" + diagnostics;
    return {};
  }
  tint::wgsl::writer::Options writerOptions;
  auto wgslResult = tint::wgsl::writer::Generate(program, writerOptions);
  if (wgslResult != tint::Success) {
    *error = errorPrefix + "tint WGSL writer failed to generate WGSL";
    return {};
  }
  if (wgslResult->wgsl.empty()) {
    *error = errorPrefix + "tint generated empty WGSL code";
    return {};
  }
  return std::move(wgslResult->wgsl);
#else
  // Unreachable in practice: the CMake wiring defines TGFX_SHADER_TOOL_HAS_TINT exactly when
  // "wgsl" can appear in --library-languages. Kept explicit so a misconfigured build fails loudly
  // instead of silently emitting an empty WebGPU bundle.
  (void)source;
  (void)stage;
  *error =
      errorPrefix + "WebGPU translation is unavailable: build with -DTGFX_BUILD_WEBGPU_BUNDLE=ON";
  return {};
#endif
}

}  // namespace tgfx
