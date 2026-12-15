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

#include "cli/pipeline/MslLanguagePlan.h"
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "cli/pipeline/msl/MslBlocks.h"
#include "compile/StageCompiler.h"
#include "core/BlockName.h"

namespace tgfx {
namespace {

// The array wrapper MSLPrinter declares every array uniform with. The translator only emits it
// beside a function that takes an array parameter, so the section cannot depend on such a function
// existing: it always carries this block, and a translated copy of the same block is skipped by the
// adapter. The assembling printer pulls the entry only for a stage whose uniform block declares an
// array, which is the one place the wrapper is referenced.
const char* const SPV_UNSAFE_ARRAY_BLOCK = R"MSL(template<typename T, size_t Num>
struct spvUnsafeArray
{
    T elements[Num ? Num : 1];
    thread T& operator [] (size_t pos) thread
    {
        return elements[pos];
    }
    constexpr const thread T& operator [] (size_t pos) const thread
    {
        return elements[pos];
    }
    device T& operator [] (size_t pos) device
    {
        return elements[pos];
    }
    constexpr const device T& operator [] (size_t pos) const device
    {
        return elements[pos];
    }
    constexpr const constant T& operator [] (size_t pos) const constant
    {
        return elements[pos];
    }
    threadgroup T& operator [] (size_t pos) threadgroup
    {
        return elements[pos];
    }
    constexpr const threadgroup T& operator [] (size_t pos) const threadgroup
    {
        return elements[pos];
    }
};)MSL";

bool CompileCatalogModule(StageCompiler* compiler, const std::string& module,
                          std::vector<uint32_t>* spirv, std::string* error) {
  const auto& stage = compiler->compileSpirv(module, ShaderStageType::Fragment, "catalog", 0);
  if (!stage.success) {
    *error = "GLSL to SPIR-V: " + stage.error;
    return false;
  }
  *spirv = stage.spirv;
  return true;
}

bool TranslateCatalogToMsl(StageCompiler* compiler, const std::vector<uint32_t>& spirv,
                           std::string* text, std::string* error) {
  const auto& translated = compiler->translateMSL(spirv, ShaderStageType::Fragment);
  if (!translated.success) {
    *error = "SPIR-V to MSL: " + translated.error;
    return false;
  }
  *text = translated.text;
  return true;
}

bool CollectMslCatalogBlocks(const std::string& text, TranslatedBlocks* blocks,
                             std::string* error) {
  return CollectMslBlocks(text, &blocks->functions, error);
}

bool AdaptMslBlocks(const std::set<std::string>& /*catalogNames*/, TranslatedBlocks* blocks,
                    std::string* error) {
  std::vector<std::string> kept = {};
  kept.reserve(blocks->functions.size());
  for (const auto& block : blocks->functions) {
    const std::string name = BlockName(block);
    if (name == "spvUnsafeArray") {
      // The wrapper travels once, as the constant block the assembling printer pulls for a stage
      // whose uniform block declares an array.
      continue;
    }
    if (block.find("spvUnsafeArray") != std::string::npos) {
      *error = name +
               ": the translation references the array wrapper, which the assembling printer "
               "pulls only for a uniform block that declares an array";
      return false;
    }
    kept.push_back(block);
  }
  blocks->functions = std::move(kept);
  return true;
}

// The marker is spirv-cross's spelling, not ours. If a translation carries a texture but the
// marker matched nothing, the translator's output changed shape and a call site would silently
// pass the texture and the sampler state the wrong way.
bool ValidateMslTextureMarkers(const std::map<std::string, std::string>& mslByName,
                               std::string* error) {
  constexpr char MSL_TEXTURE_MARKER[] = "texture2d<float>";
  constexpr char MSL_TEXTURE_FAMILY[] = "texture2d";
  bool anySamplerFunction = false;
  for (const auto& pair : mslByName) {
    if (pair.second.find(MSL_TEXTURE_MARKER) != std::string::npos) {
      anySamplerFunction = true;
      break;
    }
  }
  if (!anySamplerFunction) {
    for (const auto& pair : mslByName) {
      if (pair.second.find(MSL_TEXTURE_FAMILY) != std::string::npos) {
        *error = pair.first +
                 ": the translated function declares a texture but is not a sampler function; the "
                 "translator's texture spelling changed";
        return false;
      }
    }
  }
  return true;
}

}  // namespace

TextLanguagePlan MslLanguagePlan() {
  TextLanguagePlan plan = {};
  plan.language = ShaderLibraryLanguage::MSL;
  plan.section = "MSL section";
  plan.defines = "";
  plan.compile = CompileCatalogModule;
  plan.translate = TranslateCatalogToMsl;
  plan.collectBlocks = CollectMslCatalogBlocks;
  plan.adapt = AdaptMslBlocks;
  plan.functionName = BlockName;
  plan.declarationName = nullptr;
  plan.checkEntries = ValidateMslTextureMarkers;
  plan.constantEntryName = "__msl_array_support__";
  plan.constantEntryText = SPV_UNSAFE_ARRAY_BLOCK;
  return plan;
}

}  // namespace tgfx
