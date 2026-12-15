/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/emit/WgslCatalog.h"
#include <set>
#include <string>
#include <vector>
#include "cli/emit/BlockName.h"
#include "cli/emit/FunctionModule.h"
#include "cli/emit/WgslBlocks.h"
#include "cli/emit/WgslDeclaration.h"
#include "cli/emit/WgslMutable.h"
#include "cli/emit/WgslRewrite.h"
#include "compile/StageCompiler.h"

namespace tgfx {

bool BuildCatalogWgsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                      std::map<std::string, std::string>* wgslByName,
                      std::map<std::string, std::string>* requiresByName, std::string* error) {
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }

  std::string moduleError = {};
  const auto module = BuildCatalogModuleGLSL(entries, "#define WEBGPU\n", &moduleError);
  if (module.empty()) {
    *error = "WGSL section: " + moduleError;
    return false;
  }
  // WGSL requires implicit-lod reads in uniform control flow, so the WebGPU section selects the
  // uniform branch every conditional catalog source carries.
  const auto& wgsl = compiler->compileWgsl(module, ShaderStageType::Fragment, "catalog_wgsl", 0);
  if (!wgsl.success) {
    *error = "WGSL section: " + wgsl.error;
    return false;
  }

  std::vector<std::string> functions = {};
  std::vector<std::string> supportBlocks = {};
  if (!CollectWgslBlocks(wgsl.text, &functions, &supportBlocks, error)) {
    *error = "WGSL section: " + *error;
    return false;
  }

  // Tint stamps a suffix on a name it cannot keep unique; a catalog name loses the suffix again so
  // the runtime finds it by the symbol it links. Any other name keeps the spelling Tint chose.
  std::map<std::string, std::string> renames = {};
  for (const auto& function : functions) {
    const std::string raw = BlockName(function);
    const std::string base = WgslBaseName(raw, catalogNames);
    if (raw != base) {
      renames[raw] = base;
    }
  }
  for (auto& function : functions) {
    RenameWgslWords(&function, renames);
    if (!StripWgslPointers(&function, error)) {
      *error = "WGSL section: " + *error;
      return false;
    }
    MakeWgslParametersMutable(&function);
  }
  for (auto& block : supportBlocks) {
    RenameWgslWords(&block, renames);
    if (!StripWgslPointers(&block, error)) {
      *error = "WGSL section: " + *error;
      return false;
    }
    MakeWgslParametersMutable(&block);
  }

  // Every block becomes an entry named after the declaration it carries. A name that repeats is an
  // overload group, which one entry carries whole; a block that declares no name is a module
  // directive the shell prints itself, so the bundle carries none.
  std::map<std::string, std::string> byName = {};
  for (const auto& function : functions) {
    const std::string name = BlockName(function);
    if (!name.empty()) {
      byName[name] += function;
    }
  }
  for (const auto& block : supportBlocks) {
    const std::string name = WgslDeclaredName(block);
    if (!name.empty()) {
      byName[name] += block;
    }
  }

  // An entry requires every declaration its text mentions, which is what lets a shader pull one
  // function and receive everything that function needs and nothing else.
  std::map<std::string, std::string>
  requires = {};
  std::set<std::string> required = {};
  for (const auto& [name, text] : byName) {
    std::string list = {};
    for (const auto& [other, otherText] : byName) {
      if (other == name || !WgslMentions(text, other)) {
        continue;
      }
      if (!list.empty()) {
        list += ",";
      }
      list += other;
      required.insert(other);
    }
    requires[name] = list;
  }

  // A declaration no function mentions and the runtime never looks up is the wrapper's own
  // leftover: the dummy main's output and the dummy samplers the block collector kept.
  for (const auto& [name, text] : byName) {
    if (catalogNames.count(name) == 0 && required.count(name) == 0) {
      continue;
    }
    wgslByName->emplace(name, text);
    requiresByName->emplace(name, requires[name]);
  }
  for (const auto& name : catalogNames) {
    if (wgslByName->count(name) == 0) {
      *error = "WGSL section: '" + name + "' was never translated";
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
