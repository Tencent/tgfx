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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/emit/TranslatedCatalog.h"
#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/emit/BlockName.h"
#include "cli/emit/FunctionModule.h"
#include "cli/emit/HlslBlocks.h"
#include "cli/emit/MslBlocks.h"
#include "cli/emit/WordMatch.h"
#include "compile/StageCompiler.h"

namespace tgfx {

bool BuildTranslatedCatalogOnce(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                                const CatalogOptions& options,
                                std::map<std::string, std::string>* byName,
                                std::map<std::string, std::string>* requiresByName,
                                std::string* error) {
  const std::string section = options.section;
  const bool msl = options.language == ShaderLibraryLanguage::MSL;
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }

  std::string moduleError = {};
  const auto module = BuildCatalogModuleGLSL(entries, "", &moduleError);
  if (module.empty()) {
    *error = section + ": " + moduleError;
    return false;
  }
  const auto& spirv = compiler->compileSpirv(module, ShaderStageType::Fragment, "catalog", 0);
  if (!spirv.success) {
    *error = section + ", GLSL to SPIR-V: " + spirv.error;
    return false;
  }
  const TextStage& translated =
      msl ? compiler->translateMSL(spirv.spirv, ShaderStageType::Fragment)
          : compiler->translateHLSL(spirv.spirv, ShaderStageType::Fragment);
  if (!translated.success) {
    *error = section + ", SPIR-V to " + (msl ? "MSL" : "HLSL") + ": " + translated.error;
    return false;
  }

  std::vector<std::string> blocks = {};
  const bool collected = msl ? CollectMslBlocks(translated.text, &blocks, error)
                             : CollectHlslBlocks(translated.text, &blocks, error);
  if (!collected) {
    *error = section + ": " + *error;
    return false;
  }

  // Every block becomes an entry named after the declaration it carries. A name that repeats is an
  // overload group, which one entry carries whole.
  std::map<std::string, std::string> entriesByName = {};
  for (const auto& block : blocks) {
    const std::string name = BlockName(block);
    if (name.empty()) {
      *error = section + ": a translated block declares no name";
      return false;
    }
    if (options.rejectArrayWrapperReference) {
      if (name == "spvUnsafeArray") {
        // The wrapper travels once, as the constant block the assembling printer pulls for a stage
        // whose uniform block declares an array.
        continue;
      }
      if (block.find("spvUnsafeArray") != std::string::npos) {
        *error = section + ", " + name +
                 ": the translation references the array wrapper, which the assembling printer "
                 "pulls only for a uniform block that declares an array";
        return false;
      }
    }
    entriesByName[name] += block;
  }

  // An entry requires every declaration its text mentions, which is what lets a shader pull one
  // function and receive everything that function needs and nothing else.
  std::map<std::string, std::string>
  requires = {};
  std::set<std::string> required = {};
  for (const auto& entry : entriesByName) {
    std::string list = {};
    for (const auto& other : entriesByName) {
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

  // A declaration no function mentions and the runtime never looks up is the wrapper's own leftover.
  for (const auto& entry : entriesByName) {
    if (catalogNames.count(entry.first) == 0 && required.count(entry.first) == 0) {
      continue;
    }
    byName->emplace(entry.first, entry.second);
    requiresByName->emplace(entry.first, requires[entry.first]);
  }
  for (const auto& name : catalogNames) {
    if (byName->count(name) == 0) {
      *error = section + ": '" + name + "' was never translated";
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
