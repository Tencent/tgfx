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

#include "cli/pipeline/CatalogPipeline.h"
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "cli/catalog/FunctionModule.h"
#include "cli/pipeline/BlockLinker.h"
#include "compile/SpirvCanonicalizer.h"
#include "compile/StageCompiler.h"

namespace tgfx {

CatalogPipeline::CatalogPipeline(StageCompiler* compiler) : compiler(compiler) {
}

bool CompileRawCatalogModule(StageCompiler* compiler, const std::string& module,
                             std::vector<uint32_t>* spirv, std::string* error) {
  const auto& stage = compiler->compileSpirv(module, ShaderStageType::Fragment, "catalog", 0);
  if (!stage.success) {
    *error = stage.error;
    return false;
  }
  *spirv = stage.spirv;
  return true;
}

bool CatalogPipeline::ensureCanonical(const std::vector<CatalogEntry>& entries,
                                      const std::string& defines, CatalogCompileFn compile,
                                      const std::vector<uint32_t>** spirv, std::string* error) {
  // (1) The one module the whole catalog is translated in: every source once in dependency order,
  // so each shared helper and constant exists once and every temporary shares one numbering space.
  auto moduleIt = modules.find(defines);
  if (moduleIt == modules.end()) {
    auto module = BuildCatalogModuleGLSL(entries, defines, error);
    if (module.empty()) {
      return false;
    }
    moduleIt = modules.emplace(defines, std::move(module)).first;
  }
  // (2) Compiled to raw SPIR-V, then (3) canonicalized: the contract every translator relies on
  // (cleanup without inlining, no function writes a parameter, the module parses). Placing it here
  // holds every language to the same form, and the canonical module is kept per define set.
  auto canonicalIt = canonicalModules.find(defines);
  if (canonicalIt == canonicalModules.end()) {
    std::vector<uint32_t> words = {};
    if (!compile(compiler, moduleIt->second, &words, error)) {
      return false;
    }
    if (!CanonicalizeCatalogModule(&words, error)) {
      return false;
    }
    canonicalIt = canonicalModules.emplace(defines, std::move(words)).first;
  }
  *spirv = &canonicalIt->second;
  return true;
}

bool CatalogPipeline::canonicalModule(const std::vector<CatalogEntry>& entries, const char* defines,
                                      const std::vector<uint32_t>** spirv, std::string* error) {
  return ensureCanonical(entries, defines, CompileRawCatalogModule, spirv, error);
}

bool CatalogPipeline::run(const std::vector<CatalogEntry>& entries, const TextLanguagePlan& plan,
                          LinkedSection* section, std::string* error) {
  const std::string prefix = std::string(plan.section) + ": ";
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }

  // (1) to (3): the one module the whole catalog is translated in, compiled and canonicalized.
  // Every section that compiles the same source shares the result.
  const std::vector<uint32_t>* spirv = nullptr;
  std::string moduleError = {};
  if (!ensureCanonical(entries, plan.defines, plan.compile, &spirv, &moduleError)) {
    *error = prefix + moduleError;
    return false;
  }

  // (4) Translated from the canonical module into the language's text.
  std::string text = {};
  std::string translateError = {};
  if (!plan.translate(compiler, *spirv, &text, &translateError)) {
    *error = prefix + translateError;
    return false;
  }

  // (5) Cut into top-level blocks: functions and the declarations beside them.
  TranslatedBlocks blocks = {};
  std::string collectError = {};
  if (!plan.collectBlocks(text, &blocks, &collectError)) {
    *error = prefix + collectError;
    return false;
  }

  // (6) Repaired for the runtime's calling convention before the blocks are named.
  if (plan.adapt != nullptr) {
    std::string adaptError = {};
    if (!plan.adapt(catalogNames, &blocks, &adaptError)) {
      *error = prefix + adaptError;
      return false;
    }
  }

  // (7) Linked: named into entries, every entry tied to the entries its text mentions, entries the
  // runtime never reaches dropped, and every catalog name covered.
  if (!LinkBlocks(catalogNames, plan, blocks, prefix, section, error)) {
    return false;
  }

  // (8) The section's own check over the linked entries (MSL: the translator's texture spelling).
  if (plan.checkEntries != nullptr) {
    std::string checkError = {};
    if (!plan.checkEntries(section->entries, &checkError)) {
      *error = prefix + checkError;
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
