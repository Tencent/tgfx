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
#include <string>
#include <utility>
#include <vector>
#include "compile/GlslCompiler.h"
#include "compile/SamplerLayoutRewrite.h"
#ifdef TGFX_SHADER_TOOL_HAS_TINT
#include "src/tint/lang/spirv/reader/reader.h"
#include "src/tint/lang/wgsl/writer/writer.h"
#endif

namespace tgfx {

std::string PrepareWgslSource(const std::string& source, ShaderStageType stage,
                              std::string* error) {
#ifdef TGFX_SHADER_TOOL_HAS_TINT
  std::string compileError = {};
  auto expandedSource = PreprocessGLSL(source, stage, &compileError);
  if (expandedSource.empty()) {
    *error = "GLSL preprocess: " + compileError;
    return {};
  }
  // Template shaders wrap conditional sampler declarations in #if blocks; the rewrites of
  // RewriteSamplerLayoutForWGSL must see only the live declarations, or the reassigned binding
  // numbers would leave holes against the reflection's sampler list.
  return RewriteSamplerLayoutForWGSL(expandedSource);
#else
  // Unreachable in practice: the CMake wiring defines TGFX_SHADER_TOOL_HAS_TINT exactly when
  // "wgsl" can appear in --library-languages. Kept explicit so a misconfigured build fails loudly
  // instead of silently emitting an empty WebGPU bundle.
  (void)source;
  (void)stage;
  *error = "WebGPU translation is unavailable: build with -DTGFX_BUILD_WEBGPU_BUNDLE=ON";
  return {};
#endif
}

std::string TranslateToWGSL(const std::vector<uint32_t>& spirv, std::string* error) {
#ifdef TGFX_SHADER_TOOL_HAS_TINT
  // The reader options mirror WebGPUShaderModule::compileShader so the AOT and JIT paths produce
  // equivalent WGSL from the same shader sources.
  tint::spirv::reader::Options readerOptions;
  readerOptions.allow_non_uniform_derivatives = true;
  auto program = tint::spirv::reader::Read(spirv, readerOptions);
  if (!program.IsValid()) {
    std::string diagnostics;
    for (const auto& diag : program.Diagnostics()) {
      diagnostics += " " + diag.message.Plain();
    }
    *error = "tint SPIR-V reader:" + diagnostics;
    return {};
  }
  tint::wgsl::writer::Options writerOptions;
  auto wgslResult = tint::wgsl::writer::Generate(program, writerOptions);
  if (wgslResult != tint::Success) {
    *error = "tint WGSL writer failed to generate WGSL";
    return {};
  }
  if (wgslResult->wgsl.empty()) {
    *error = "tint generated empty WGSL code";
    return {};
  }
  return std::move(wgslResult->wgsl);
#else
  (void)spirv;
  *error = "WebGPU translation is unavailable: build with -DTGFX_BUILD_WEBGPU_BUNDLE=ON";
  return {};
#endif
}

}  // namespace tgfx
