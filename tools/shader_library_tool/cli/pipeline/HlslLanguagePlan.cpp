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

#include "cli/pipeline/HlslLanguagePlan.h"
#include <string>
#include <vector>
#include "cli/pipeline/CatalogPipeline.h"
#include "cli/pipeline/hlsl/HlslBlocks.h"
#include "compile/HlslTranslator.h"
#include "core/BlockName.h"

namespace tgfx {
namespace {

std::string TranslateCatalogToHlsl(const std::vector<uint32_t>& spirv, std::string* error) {
  auto text = TranslateToHLSL(spirv, ShaderStageType::Fragment, error);
  if (text.empty()) {
    *error = "SPIR-V to HLSL: " + *error;
  }
  return text;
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
  plan.compile = CompileRawCatalogModule;
  plan.translate = TranslateCatalogToHlsl;
  plan.collectBlocks = CollectHlslCatalogBlocks;
  plan.adapt = nullptr;
  plan.functionName = BlockName;
  plan.declarationName = nullptr;
  return plan;
}

}  // namespace tgfx
