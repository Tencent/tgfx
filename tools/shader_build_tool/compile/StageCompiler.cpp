///////////////////////////////////////////////////////////////////////////////////////////////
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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include "StageCompiler.h"
#include <string>
#include <utility>
#include <vector>
#include "compile/GlslCompiler.h"
#include "compile/HlslTranslator.h"
#include "compile/MslTranslator.h"
#include "compile/SpirvCanonicalizer.h"
#include "compile/WgslTranslator.h"

namespace tgfx {
namespace {

// The reuse key of one stage: the kind of work, the stage, the name the compiler receives, and the
// exact input. A NUL separator keeps two different inputs from ever producing one key, since no
// field of the shader sources contains it.
std::string TextKey(const char* kind, ShaderStageType stage, const std::string& name,
                    const std::string& source) {
  std::string key = kind;
  key += '\0';
  key += std::to_string(static_cast<int>(stage));
  key += '\0';
  key += name;
  key += '\0';
  key += source;
  return key;
}

std::string ModuleKey(const char* kind, ShaderStageType stage, const std::vector<uint32_t>& spirv) {
  std::string key = kind;
  key += '\0';
  key += std::to_string(static_cast<int>(stage));
  key += '\0';
  key.append(reinterpret_cast<const char*>(spirv.data()), spirv.size() * sizeof(uint32_t));
  return key;
}

}  // namespace

const SpirvStage& StageCompiler::compileSpirv(const std::string& source, ShaderStageType stage,
                                              const std::string& shaderName,
                                              uint32_t variantIndex) {
  // shaderc receives shaderName_variant_N as the input file name, so it is part of the input.
  auto key =
      TextKey("spirv", stage, shaderName + "_variant_" + std::to_string(variantIndex), source);
  auto it = spirvCache.find(key);
  if (it != spirvCache.end()) {
    return it->second;
  }
  SpirvStage entry = {};
  entry.spirv = CompileGLSL(source, stage, shaderName, variantIndex, &entry.error);
  entry.success = !entry.spirv.empty();
  return spirvCache.emplace(std::move(key), std::move(entry)).first->second;
}

const TextStage& StageCompiler::compileWgsl(const std::string& source, ShaderStageType stage,
                                            const std::string& shaderName, uint32_t variantIndex) {
  auto key =
      TextKey("wgsl", stage, shaderName + "_variant_" + std::to_string(variantIndex), source);
  auto it = wgslCache.find(key);
  if (it != wgslCache.end()) {
    return it->second;
  }
  TextStage entry = {};
  entry.text = CompileGLSLToWGSL(source, stage, shaderName, variantIndex, &entry.error);
  entry.success = !entry.text.empty();
  return wgslCache.emplace(std::move(key), std::move(entry)).first->second;
}

const TextStage& StageCompiler::translateMSL(const std::vector<uint32_t>& spirv,
                                             ShaderStageType stage) {
  auto key = ModuleKey("msl", stage, spirv);
  auto it = mslCache.find(key);
  if (it != mslCache.end()) {
    return it->second;
  }
  TextStage entry = {};
  auto optimized = spirv;
  if (!OptimizeForTranslation(&optimized, &entry.error)) {
    return mslCache.emplace(std::move(key), std::move(entry)).first->second;
  }
  entry.text = TranslateToMSL(optimized, stage, &entry.error);
  entry.success = !entry.text.empty();
  return mslCache.emplace(std::move(key), std::move(entry)).first->second;
}

const TextStage& StageCompiler::translateHLSL(const std::vector<uint32_t>& spirv,
                                              ShaderStageType stage) {
  auto key = ModuleKey("hlsl", stage, spirv);
  auto it = hlslCache.find(key);
  if (it != hlslCache.end()) {
    return it->second;
  }
  TextStage entry = {};
  auto optimized = spirv;
  if (!OptimizeForTranslation(&optimized, &entry.error)) {
    return hlslCache.emplace(std::move(key), std::move(entry)).first->second;
  }
  entry.text = TranslateToHLSL(optimized, stage, &entry.error);
  entry.success = !entry.text.empty();
  return hlslCache.emplace(std::move(key), std::move(entry)).first->second;
}

}  // namespace tgfx
