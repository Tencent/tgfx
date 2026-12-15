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
#include <vector>
#include "cli/catalog/FunctionModule.h"
#include "compile/StageCompiler.h"
#include "core/WordMatch.h"

namespace tgfx {

CatalogPipeline::CatalogPipeline(StageCompiler* compiler) : compiler(compiler) {
}

bool CatalogPipeline::run(const std::vector<CatalogEntry>& entries, const TextLanguagePlan& plan,
                          LinkedSection* section, std::string* error) {
  const std::string prefix = std::string(plan.section) + ": ";
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }

  // (1) The one module the whole catalog is translated in: every source once in dependency order,
  // so each shared helper and constant exists once and every temporary shares one numbering space.
  std::string moduleError = {};
  const std::string module = BuildCatalogModuleGLSL(entries, plan.defines, &moduleError);
  if (module.empty()) {
    *error = prefix + moduleError;
    return false;
  }

  // (2) Translated to the language's text; the stage compiler caches the module per input.
  std::string text = {};
  std::string translateError = {};
  if (!plan.translate(compiler, module, &text, &translateError)) {
    *error = prefix + translateError;
    return false;
  }

  // (3) Cut into top-level blocks: functions and the declarations beside them.
  TranslatedBlocks blocks = {};
  std::string collectError = {};
  if (!plan.collectBlocks(text, &blocks, &collectError)) {
    *error = prefix + collectError;
    return false;
  }

  // (4) Repaired for the runtime's calling convention before the blocks are named.
  if (plan.adapt != nullptr) {
    std::string adaptError = {};
    if (!plan.adapt(catalogNames, &blocks, &adaptError)) {
      *error = prefix + adaptError;
      return false;
    }
  }

  // (5) Every block becomes an entry named after the declaration it carries. A name that repeats
  // is an overload group, which one entry carries whole; a declaration block that names nothing is
  // a module directive the shell prints itself, so the bundle carries none.
  std::map<std::string, std::string> byName = {};
  for (const auto& block : blocks.functions) {
    const std::string name = plan.functionName(block);
    if (name.empty()) {
      *error = prefix + "a translated block declares no name";
      return false;
    }
    byName[name] += block;
  }
  if (plan.declarationName != nullptr) {
    for (const auto& block : blocks.declarations) {
      const std::string name = plan.declarationName(block);
      if (!name.empty()) {
        byName[name] += block;
      }
    }
  }

  // (6) An entry requires every declaration its text mentions, which is what lets a shader pull
  // one function and receive everything that function needs and nothing else.
  std::map<std::string, std::string>
  requires = {};
  std::set<std::string> required = {};
  for (const auto& entry : byName) {
    std::string list = {};
    for (const auto& other : byName) {
      if (other.first == entry.first || !MentionsWord(entry.second, other.first)) {
        continue;
      }
      if (!list.empty()) {
        list += ",";
      }
      list += other.first;
      required.insert(other.first);
    }
    requires[entry.first] = list;
  }

  // (7) A declaration no function mentions and the runtime never looks up is the wrapper's own
  // leftover: the dummy entry's output and the dummy samplers the collectors kept.
  for (const auto& entry : byName) {
    if (catalogNames.count(entry.first) == 0 && required.count(entry.first) == 0) {
      continue;
    }
    section->entries.emplace(entry.first, entry.second);
    section->requires.emplace(entry.first, requires[entry.first]);
  }
  for (const auto& name : catalogNames) {
    if (section->entries.count(name) == 0) {
      *error = prefix + "'" + name + "' was never translated";
      return false;
    }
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
