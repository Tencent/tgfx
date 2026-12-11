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

#include "cli/emit/HlslCatalog.h"
#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/Dependency.h"
#include "cli/emit/BlockName.h"
#include "cli/emit/FunctionModule.h"
#include "cli/emit/HlslBlocks.h"
#include "compile/StageCompiler.h"

namespace tgfx {

bool BuildCatalogHlsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                      std::map<std::string, std::string>* hlslByName,
                      std::set<std::string>* skipped, std::string* support, std::string* error) {
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }
  std::set<std::string> supportSeen = {};
  uint32_t moduleIndex = 0;
  for (const auto& entry : entries) {
    if (TakesOpenGLOnlySampler(entry)) {
      skipped->insert(entry.name);
      continue;
    }
    std::set<std::string> done = {};
    std::vector<const CatalogEntry*> ordered = {};
    if (!CollectDependencyOrder(entries, entry, &done, &ordered, error)) {
      return false;
    }
    const std::string glsl = BuildFunctionModuleGLSL(entry, ordered, "", error);
    if (glsl.empty()) {
      return false;
    }
    // The MSL pass spells the same name for the same module: both translations start from one
    // SPIR-V compile of one GLSL text, so the second pass reuses the first pass's module instead
    // of paying the compile again.
    const auto& spirv =
        compiler->compileSpirv(glsl, ShaderStageType::Fragment, "catalog", moduleIndex++);
    if (!spirv.success) {
      *error = "HLSL section, " + entry.name + ": GLSL to SPIR-V: " + spirv.error;
      return false;
    }
    const auto& hlsl = compiler->translateHLSL(spirv.spirv, ShaderStageType::Fragment);
    if (!hlsl.success) {
      *error = "HLSL section, " + entry.name + ": SPIR-V to HLSL: " + hlsl.error;
      return false;
    }
    std::vector<std::string> blocks = {};
    if (!CollectHlslBlocks(hlsl.text, &blocks, error)) {
      *error = "HLSL section, " + entry.name + ": " + *error;
      return false;
    }
    bool found = false;
    for (const auto& block : blocks) {
      const std::string name = BlockName(block);
      if (catalogNames.find(name) == catalogNames.end()) {
        // A helper the translator emitted for this function alone: the support text carries it
        // once, ahead of every function the assembler pulls. The set compares whole blocks, so
        // one block cannot hide inside another.
        if (supportSeen.insert(block).second) {
          *support += block;
          *support += '\n';
        }
        continue;
      }
      if (name == entry.name) {
        found = true;
      }
      hlslByName->emplace(name, block);
    }
    if (!found) {
      *error = "HLSL section, " + entry.name + ": the translated module lost the function";
      return false;
    }
  }
  for (const auto& name : catalogNames) {
    if (skipped->count(name) != 0) {
      continue;
    }
    if (hlslByName->find(name) == hlslByName->end()) {
      *error = "HLSL section: '" + name + "' was never translated";
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
