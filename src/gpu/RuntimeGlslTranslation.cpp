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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "RuntimeGlslTranslation.h"
#include <mutex>
#include <unordered_map>
#include "gpu/ProgramAssembler.h"
#include "gpu/glslfront/GlslFront.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/TextDialect.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#if defined(TGFX_USE_METAL)
#include "gpu/metal/MSLPrinter.h"
#endif
#if defined(TGFX_USE_D3D12)
#include "gpu/hlsl/HLSLPrinter.h"
#endif
#if defined(TGFX_USE_WEBGPU)
#include "gpu/webgpu/WGSLPrinter.h"
#endif
#if defined(TGFX_USE_VULKAN)
#include "gpu/spirv/SPIRVProgramBuilder.h"
#include "gpu/spirv/SPIRVShaderBuilder.h"
#endif

namespace tgfx {
namespace {

/// How many lowered stages the process keeps. A runtime effect builds its two stages once, and a
/// program that rebuilds the same source gets the cached payload; the limit only bounds memory.
constexpr size_t kTranslationCacheLimit = 64;

std::mutex& TranslationCacheMutex() {
  static std::mutex mutex;
  return mutex;
}

std::unordered_map<std::string, RuntimeGlslStage>& TranslationCache() {
  static std::unordered_map<std::string, RuntimeGlslStage> cache;
  return cache;
}

std::string TranslationKey(const std::string& source, ShaderStage stage, ShaderCodeFormat target) {
  return std::to_string(static_cast<int>(stage)) + ":" + std::to_string(static_cast<int>(target)) +
         ":" + source;
}

#if defined(TGFX_USE_METAL) || defined(TGFX_USE_D3D12) || defined(TGFX_USE_WEBGPU)
/// Prints one stage through the text route: the body and the library text the stage embeds, then
/// the shell that declares the interface around them.
bool EmitText(const ProgramIR& program, ShaderStage stage, const TextDialect& dialect,
              StageShellPrinter shell, RuntimeGlslStage* out, std::string* error) {
  std::string body = {};
  std::string functions = {};
  if (!ProgramAssembler().assembleStage(program, dialect, stage, &body, &functions)) {
    *error = "the stage body could not be assembled";
    return false;
  }
  StageShellInputs inputs = {};
  inputs.stage = stage;
  inputs.interface = &program.interface;
  inputs.body = body;
  inputs.functions = functions;
  out->text = shell(dialect, inputs);
  if (out->text.empty()) {
    *error = "the stage shell could not be printed";
    return false;
  }
  const auto slot =
      static_cast<unsigned>(dialect.uniformSlots[stage == ShaderStage::Vertex ? 0 : 1]);
  for (const auto& block : program.interface.uniformBlocks) {
    if (block.stage == stage && !block.name.empty() && slot <= static_cast<unsigned>(INT32_MAX)) {
      out->uniformSlots[block.name] = slot;
    }
  }
  return true;
}
#endif

#if defined(TGFX_USE_VULKAN)
bool EmitSpirv(const ProgramIR& program, ShaderStage stage, RuntimeGlslStage* out,
               std::string* error) {
  const auto& bundle = SPIRVOperatorBundle();
  std::vector<uint32_t> words = {};
  if (stage == ShaderStage::Vertex) {
    SPIRVVertexShaderBuilder builder = {};
    builder.SetOperatorBundle(&bundle);
    if (!builder.Begin(error) || !builder.EmitStage(program, stage, error)) {
      return false;
    }
    words = builder.Finish(error);
  } else {
    SPIRVFragmentShaderBuilder builder = {};
    builder.SetOperatorBundle(&bundle);
    if (!builder.Begin(error) || !builder.EmitStage(program, stage, error)) {
      return false;
    }
    words = builder.Finish(error);
  }
  if (words.empty()) {
    return false;
  }
  out->words = std::move(words);
  for (const auto& block : program.interface.uniformBlocks) {
    if (block.stage == stage && !block.name.empty()) {
      out->uniformSlots[block.name] = block.binding;
    }
  }
  return true;
}
#endif

}  // namespace

bool TranslateRuntimeGlslStage(const std::string& source, ShaderStage stage,
                               ShaderCodeFormat target, RuntimeGlslStage* out, std::string* error) {
  if (out == nullptr || error == nullptr) {
    return false;
  }
  const auto key = TranslationKey(source, stage, target);
  {
    std::lock_guard<std::mutex> lock(TranslationCacheMutex());
    const auto found = TranslationCache().find(key);
    if (found != TranslationCache().end()) {
      *out = found->second;
      return true;
    }
  }
  ProgramIRBuilder builder = {};
  std::string frontError = {};
  if (!glslfront::BuildGlslStage(source, stage, &builder, &frontError)) {
    *error = frontError;
    return false;
  }
  std::string validationError = {};
  if (!ValidateProgramIRStage(builder.IR(), stage, &validationError)) {
    *error = validationError;
    return false;
  }
  RuntimeGlslStage lowered = {};
  lowered.interface = builder.IR().interface;
  bool emitted = false;
  switch (target) {
#if defined(TGFX_USE_METAL)
    case ShaderCodeFormat::MSL:
      emitted = EmitText(builder.IR(), stage, MSLPrinter::Dialect(), MSLPrinter::PrintStage,
                         &lowered, error);
      break;
#endif
#if defined(TGFX_USE_D3D12)
    case ShaderCodeFormat::HLSL:
      emitted = EmitText(builder.IR(), stage, HLSLPrinter::Dialect(), HLSLPrinter::PrintStage,
                         &lowered, error);
      break;
#endif
#if defined(TGFX_USE_WEBGPU)
    case ShaderCodeFormat::WGSL: {
      // The internal dialect flips the clip-space y for the programs the IR builders author. A
      // runtime GLSL stage is authored in the convention the removed translation layer passed
      // through on WebGPU, which does not flip it, so the stage keeps the y it wrote.
      TextDialect dialect = WGSLPrinter::Dialect();
      dialect.flipPositionY = false;
      emitted = EmitText(builder.IR(), stage, dialect, WGSLPrinter::PrintStage, &lowered, error);
      break;
    }
#endif
#if defined(TGFX_USE_VULKAN)
    case ShaderCodeFormat::SPIRV:
      emitted = EmitSpirv(builder.IR(), stage, &lowered, error);
      break;
#endif
    default:
      *error = "this build carries no route to the requested shader format";
      return false;
  }
  if (!emitted) {
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(TranslationCacheMutex());
    if (TranslationCache().size() >= kTranslationCacheLimit) {
      TranslationCache().clear();
    }
    TranslationCache().emplace(key, lowered);
  }
  *out = std::move(lowered);
  return true;
}

}  // namespace tgfx
