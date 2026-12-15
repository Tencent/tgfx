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

#include "cli/pipeline/WgslLanguagePlan.h"
#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/pipeline/wgsl/WgslBlocks.h"
#include "cli/pipeline/wgsl/WgslNames.h"
#include "cli/pipeline/wgsl/WgslRewrite.h"
#include "compile/StageCompiler.h"
#include "compile/WgslTranslator.h"
#include "core/BlockName.h"

namespace tgfx {
namespace {

bool CompileCatalogModule(StageCompiler* compiler, const std::string& module,
                          std::vector<uint32_t>* spirv, std::string* error) {
  // WGSL requires implicit-lod reads in uniform control flow, so the WebGPU section selects the
  // uniform branch every conditional catalog source carries.
  const std::string prepared = PrepareWgslSource(module, ShaderStageType::Fragment, error);
  if (prepared.empty()) {
    return false;
  }
  const auto& stage =
      compiler->compileSpirv(prepared, ShaderStageType::Fragment, "catalog_wgsl", 0);
  if (!stage.success) {
    *error = "GLSL to SPIR-V: " + stage.error;
    return false;
  }
  *spirv = stage.spirv;
  return true;
}

bool TranslateCatalogToWgsl(StageCompiler* /*compiler*/, const std::vector<uint32_t>& spirv,
                            std::string* text, std::string* error) {
  *text = TranslateToWGSL(spirv, error);
  return !text->empty();
}

bool CollectWgslCatalogBlocks(const std::string& text, TranslatedBlocks* blocks,
                              std::string* error) {
  return CollectWgslBlocks(text, &blocks->functions, &blocks->declarations, error);
}

bool AdaptWgslBlocks(const std::set<std::string>& catalogNames, TranslatedBlocks* blocks,
                     std::string* error) {
  // Tint stamps a suffix on a name it cannot keep unique; a catalog name loses the suffix again so
  // the runtime finds it by the symbol it links. Any other name keeps the spelling Tint chose.
  std::map<std::string, std::string> renames = {};
  for (const auto& function : blocks->functions) {
    const std::string raw = BlockName(function);
    const std::string base = WgslBaseName(raw, catalogNames);
    if (raw != base) {
      renames[raw] = base;
    }
  }
  for (auto& function : blocks->functions) {
    RenameWgslWords(&function, renames);
    if (!StripWgslPointers(&function, error)) {
      return false;
    }
    RenameWgslReservedParameters(&function);
  }
  for (auto& block : blocks->declarations) {
    RenameWgslWords(&block, renames);
    if (!StripWgslPointers(&block, error)) {
      return false;
    }
    RenameWgslReservedParameters(&block);
  }
  return true;
}

}  // namespace

TextLanguagePlan WgslLanguagePlan() {
  TextLanguagePlan plan = {};
  plan.language = ShaderLibraryLanguage::WGSL;
  plan.section = "WGSL section";
  plan.defines = "#define WEBGPU\n";
  plan.compile = CompileCatalogModule;
  plan.translate = TranslateCatalogToWgsl;
  plan.collectBlocks = CollectWgslCatalogBlocks;
  plan.adapt = AdaptWgslBlocks;
  plan.functionName = BlockName;
  plan.declarationName = WgslDeclaredName;
  return plan;
}

}  // namespace tgfx
