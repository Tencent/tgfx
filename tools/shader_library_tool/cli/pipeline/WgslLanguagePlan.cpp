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
#include <cctype>
#include <cstdlib>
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

// The preprocessed text carries no #line, so a compiler diagnostic's line number points into the
// assembled source rather than the .glsl it came from. Return the diagnostic with the named line and
// its neighbours annotated, so the reader does not have to count includes by hand.
std::string WithSourceContext(const std::string& source, const std::string& diagnostic) {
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
    return diagnostic;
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
    return diagnostic;
  }
  const size_t first = target > 2 ? target - 2 : 0;
  const size_t last = target + 2 < lines.size() ? target + 2 : lines.size() - 1;
  std::string context;
  for (size_t index = first; index <= last; ++index) {
    context += std::to_string(index + 1) + " | " + lines[index] + "\n";
  }
  return diagnostic + "\n" + context;
}

bool CompileCatalogModule(StageCompiler* compiler, ShaderStageType stageType,
                          const std::string& module, std::vector<uint32_t>* spirv,
                          std::string* error) {
  // WGSL requires implicit-lod reads in uniform control flow, so the WebGPU section selects the
  // uniform branch every conditional catalog source carries.
  const std::string prepared = PrepareWgslSource(module, stageType, error);
  if (prepared.empty()) {
    return false;
  }
  const auto& stage = compiler->compileSpirv(prepared, stageType, "catalog_wgsl", 0);
  if (!stage.success) {
    *error = "GLSL to SPIR-V: " + WithSourceContext(prepared, stage.error);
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
