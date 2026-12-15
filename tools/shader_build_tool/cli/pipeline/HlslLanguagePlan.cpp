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

#include "cli/pipeline/HlslLanguagePlan.h"
#include <string>
#include <vector>
#include "cli/pipeline/hlsl/HlslBlocks.h"
#include "compile/StageCompiler.h"
#include "core/BlockName.h"

namespace tgfx {
namespace {

bool CompileCatalogModule(StageCompiler* compiler, const std::string& module,
                          std::vector<uint32_t>* spirv, std::string* error) {
  const auto& stage = compiler->compileSpirv(module, ShaderStageType::Fragment, "catalog", 0);
  if (!stage.success) {
    *error = "GLSL to SPIR-V: " + stage.error;
    return false;
  }
  *spirv = stage.spirv;
  return true;
}

bool TranslateCatalogToHlsl(StageCompiler* compiler, const std::vector<uint32_t>& spirv,
                            std::string* text, std::string* error) {
  const auto& translated = compiler->translateHLSL(spirv, ShaderStageType::Fragment);
  if (!translated.success) {
    *error = "SPIR-V to HLSL: " + translated.error;
    return false;
  }
  *text = translated.text;
  return true;
}

bool CollectHlslCatalogBlocks(const std::string& text, TranslatedBlocks* blocks,
                              std::string* error) {
  return CollectHlslBlocks(text, &blocks->functions, error);
}

}  // namespace

TextLanguagePlan HlslLanguagePlan() {
  TextLanguagePlan plan = {};
  plan.language = ShaderLibraryLanguage::HLSL;
  plan.section = "HLSL section";
  plan.defines = "";
  plan.compile = CompileCatalogModule;
  plan.translate = TranslateCatalogToHlsl;
  plan.collectBlocks = CollectHlslCatalogBlocks;
  plan.adapt = nullptr;
  plan.functionName = BlockName;
  plan.declarationName = nullptr;
  return plan;
}

}  // namespace tgfx
