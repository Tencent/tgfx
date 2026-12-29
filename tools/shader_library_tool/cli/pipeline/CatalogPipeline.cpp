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

#include "cli/pipeline/CatalogPipeline.h"
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "cli/catalog/CatalogScan.h"
#include "cli/catalog/FunctionModule.h"
#include "cli/pipeline/BlockLinker.h"
#include "cli/pipeline/WgslLanguagePlan.h"
#include "compile/SpirvCanonicalizer.h"
#include "compile/SpirvSplitter.h"
#include "compile/StageCompiler.h"

namespace tgfx {
namespace {

bool HasStage(const std::vector<CatalogEntry>& entries, const char* stage) {
  for (const auto& entry : entries) {
    if (entry.opStage == stage) return true;
  }
  return false;
}

bool EntryNameLessThan(const CatalogEntry& entry, const std::string& name) {
  return entry.name < name;
}

}  // namespace

CatalogPipeline::CatalogPipeline(StageCompiler* compiler, const std::string& shaderDir)
    : compiler(compiler), shaderDir(shaderDir) {
}

// Raw GLSL uses the catalog order as the #line source number. A warning can precede the
// actual error, so resolve every diagnostic and leave unrecognized lines intact.
void CatalogPipeline::resolveLocations(const std::vector<CatalogEntry>& entries,
                                       std::string* error) const {
  std::error_code ec;
  auto root = std::filesystem::absolute(shaderDir, ec);
  if (ec) root = shaderDir;
  if (error->find("[catalog variant 0] ") == 0) {
    (*error)[error->find(']') + 1] = '\n';
  }
  size_t start = 0;
  while (start < error->size()) {
    size_t id = 0;
    auto first = error->data() + start;
    auto end = error->data() + error->size();
    auto parsed = std::from_chars(first, end, id);
    if (parsed.ec == std::errc{} && parsed.ptr < end && *parsed.ptr == ':' && id != 0) {
      for (const auto& entry : entries) {
        if (entry.order == id) {
          const auto next = error->find('\n', start);
          const auto detail = start + static_cast<size_t>(parsed.ptr - first) + 1;
          auto message = CatalogDiagnostic((root / entry.path).generic_string(),
                                           error->substr(detail, next - detail));
          error->replace(start, next - start, message);
          start += message.size();
          break;
        }
      }
    }
    auto next = error->find('\n', start);
    if (next == std::string::npos) break;
    start = next + 1;
  }
}

bool CompileRawCatalogModule(StageCompiler* compiler, ShaderStageType stageType,
                             const std::string& module, std::vector<uint32_t>* spirv,
                             std::string* error) {
  const auto& stage = compiler->compileSpirv(module, stageType, "catalog", 0);
  if (!stage.success) {
    *error = stage.error;
    return false;
  }
  *spirv = stage.spirv;
  return true;
}

bool CatalogPipeline::validateStages(const std::vector<CatalogEntry>& entries, uint32_t targets,
                                     std::string* error) {
  for (bool vertex : {true, false}) {
    auto name = vertex ? "vertex" : "fragment";
    if (!HasStage(entries, name)) continue;
    auto stage = vertex ? ShaderStageType::Vertex : ShaderStageType::Fragment;
    auto kind = vertex ? ModuleKind::Vertex : ModuleKind::Fragment;
    auto module = BuildCatalogModuleGLSL(entries, "", error, kind);
    if (module.empty()) return false;
    std::vector<uint32_t> words;
    if (!CompileRawCatalogModule(compiler, stage, module, &words, error)) {
      resolveLocations(entries, error);
      *error = std::string(name) + " validation: " + *error;
      return false;
    }
    for (const auto& fn : UniformExecutionFunctions(words)) {
      auto it = std::lower_bound(entries.begin(), entries.end(), fn, EntryNameLessThan);
      if (it == entries.end() || it->name != fn || !it->lastSensitive) {
        *error = "unaccounted derivative or implicit LOD in " + fn;
        return false;
      }
    }
    if (targets & ShaderLibraryLanguageMask(ShaderLibraryLanguage::WGSL)) {
      auto plan = WgslLanguagePlan();
      module.insert(module.find('\n') + 1, plan.defines);
      if (!plan.compile(compiler, stage, module, &words, error)) return false;
    }
  }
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
  auto& cache = canonicalModules[compile];
  auto canonicalIt = cache.find(defines);
  if (canonicalIt == cache.end()) {
    std::vector<uint32_t> words = {};
    if (!compile(compiler, ShaderStageType::Fragment, moduleIt->second, &words, error)) {
      if (compile == CompileRawCatalogModule) resolveLocations(entries, error);
      return false;
    }
    if (!CanonicalizeCatalogModule(&words, error)) {
      return false;
    }
    canonicalIt = cache.emplace(defines, std::move(words)).first;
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
