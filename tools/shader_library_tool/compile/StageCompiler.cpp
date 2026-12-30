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
#include "compile/GlslCompiler.h"

namespace tgfx {
namespace {

// Keep the stage, diagnostic filename and exact GLSL source distinct.
std::string TextKey(ShaderStageType stage, const std::string& name, const std::string& source) {
  std::string key = std::to_string(static_cast<int>(stage));
  key += '\0';
  key += name;
  key += '\0';
  key += source;
  return key;
}

}  // namespace

const SpirvStage& StageCompiler::compileSpirv(const std::string& source, ShaderStageType stage,
                                              const std::string& shaderName,
                                              uint32_t variantIndex) {
  // shaderc receives shaderName_variant_N as the input file name, so it is part of the input.
  auto key = TextKey(stage, shaderName + "_variant_" + std::to_string(variantIndex), source);
  auto it = spirvCache.find(key);
  if (it != spirvCache.end()) {
    return it->second;
  }
  SpirvStage entry = {};
  entry.spirv = CompileGLSL(source, stage, shaderName, variantIndex, &entry.error);
  entry.success = !entry.spirv.empty();
  return spirvCache.emplace(std::move(key), std::move(entry)).first->second;
}

}  // namespace tgfx
