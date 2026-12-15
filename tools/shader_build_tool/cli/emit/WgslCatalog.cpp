/////////////////////////////////////////////////////////////////////////////////////////////////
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
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/emit/WgslCatalog.h"
#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/Dependency.h"
#include "cli/emit/BlockName.h"
#include "cli/emit/FunctionModule.h"
#include "cli/emit/WgslBlocks.h"
#include "cli/emit/WgslMutable.h"
#include "cli/emit/WgslRewrite.h"
#include "compile/StageCompiler.h"

namespace tgfx {

bool BuildCatalogWgsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                      std::map<std::string, std::string>* wgslByName, std::string* support,
                      std::string* error) {
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }
  std::set<std::string> supportSeen = {};
  std::set<std::string> supportFunctionNames = {};
  uint32_t moduleIndex = 0;
  for (const auto& entry : entries) {
    std::set<std::string> done = {};
    std::vector<const CatalogEntry*> ordered = {};
    if (!CollectDependencyOrder(entries, entry, &done, &ordered, error)) {
      return false;
    }
    // WGSL requires implicit-lod reads in uniform control flow, so the WebGPU section selects the
    // uniform branch every conditional catalog source carries.
    const std::string glsl = BuildFunctionModuleGLSL(entry, ordered, "#define WEBGPU\n", error);
    if (glsl.empty()) {
      return false;
    }
    const auto& wgsl =
        compiler->compileWgsl(glsl, ShaderStageType::Fragment, "catalog_wgsl", moduleIndex++);
    if (!wgsl.success) {
      *error = "WGSL section, " + entry.name + ": " + wgsl.error;
      return false;
    }
    std::vector<std::string> functions = {};
    std::vector<std::string> supportBlocks = {};
    if (!CollectWgslBlocks(wgsl.text, &functions, &supportBlocks, error)) {
      *error = "WGSL section, " + entry.name + ": " + *error;
      return false;
    }
    std::set<std::string> knownNames = catalogNames;
    for (const auto* dependency : ordered) {
      knownNames.insert(dependency->name);
    }
    std::map<std::string, std::string> renames = {};
    for (const auto& function : functions) {
      const std::string raw = BlockName(function);
      const std::string base = WgslBaseName(raw, knownNames);
      if (raw != base) {
        renames[raw] = base;
      }
    }
    for (auto& function : functions) {
      RenameWgslWords(&function, renames);
      if (!StripWgslPointers(&function, error)) {
        return false;
      }
      MakeWgslParametersMutable(&function);
    }
    for (auto& block : supportBlocks) {
      RenameWgslWords(&block, renames);
      if (!StripWgslPointers(&block, error)) {
        return false;
      }
      MakeWgslParametersMutable(&block);
    }
    for (const auto& block : supportBlocks) {
      if (supportSeen.insert(block).second) {
        *support += block;
      }
    }
    bool found = false;
    for (const auto& function : functions) {
      const std::string name = BlockName(function);
      if (name.empty()) {
        continue;
      }
      if (catalogNames.find(name) != catalogNames.end()) {
        wgslByName->emplace(name, function);
        if (name == entry.name) {
          found = true;
        }
      } else if (supportFunctionNames.insert(name).second) {
        // Two entries translate the same helper with different temporaries, so the texts differ
        // while the name repeats; a second declaration would be a redeclaration in WGSL.
        if (supportSeen.insert(function).second) {
          *support += function;
        }
      }
    }
    if (!found) {
      *error = "WGSL section, " + entry.name + ": the translated module lost the function";
      return false;
    }
  }
  for (const auto& name : catalogNames) {
    if (wgslByName->find(name) == wgslByName->end()) {
      *error = "WGSL section: '" + name + "' was never translated";
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
