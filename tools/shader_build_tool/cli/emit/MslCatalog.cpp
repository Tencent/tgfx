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

#include "cli/emit/MslCatalog.h"
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/Dependency.h"
#include "cli/emit/BlockName.h"
#include "cli/emit/FunctionModule.h"
#include "cli/emit/MslBlocks.h"
#include "compile/StageCompiler.h"

namespace tgfx {

// The array wrapper MSLPrinter declares every array uniform with. The translator only emits it
// beside a function that takes an array parameter, so the support text cannot depend on such a
// function existing: it always carries this block, and a translated copy of the same block is
// skipped by the duplicate check. The assembling printer pulls the entry only for a stage whose
// uniform block declares an array, which is the one place the wrapper is referenced.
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

bool BuildCatalogMsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                     std::map<std::string, std::string>* mslByName, std::set<std::string>* skipped,
                     std::string* arraySupport, std::string* helperSupport,
                     std::set<std::string>* helperUsers, std::string* error) {
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }
  std::set<std::string> helperSeen = {SPV_UNSAFE_ARRAY_BLOCK};
  *arraySupport += SPV_UNSAFE_ARRAY_BLOCK;
  *arraySupport += '\n';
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
    // The HLSL pass spells the same name for the same module: both translations start from one
    // SPIR-V compile of one GLSL text, so the second pass reuses the first pass's module instead
    // of paying the compile again.
    const auto& spirv =
        compiler->compileSpirv(glsl, ShaderStageType::Fragment, "catalog", moduleIndex++);
    if (!spirv.success) {
      *error = "MSL section, " + entry.name + ": GLSL to SPIR-V: " + spirv.error;
      return false;
    }
    const auto& msl = compiler->translateMSL(spirv.spirv, ShaderStageType::Fragment);
    if (!msl.success) {
      *error = "MSL section, " + entry.name + ": SPIR-V to MSL: " + msl.error;
      return false;
    }
    std::vector<std::string> blocks = {};
    if (!CollectMslBlocks(msl.text, &blocks, error)) {
      *error = "MSL section, " + entry.name + ": " + *error;
      return false;
    }
    bool found = false;
    bool needsHelpers = false;
    for (const auto& block : blocks) {
      const std::string name = BlockName(block);
      if (catalogNames.find(name) == catalogNames.end()) {
        // A helper the translator emitted for this function alone: the helper support carries it
        // once, and the set compares whole blocks so one block cannot hide inside another. The
        // function that produced one cannot compile without it, so it joins helperUsers and the
        // bundle records the dependency on the helper entry.
        needsHelpers = true;
        if (helperSeen.insert(block).second) {
          *helperSupport += block;
          *helperSupport += '\n';
        }
        continue;
      }
      if (block.find("spvUnsafeArray") != std::string::npos) {
        // The wrapper has to precede the struct that declares it, while a requires edge lands
        // behind that struct, so a function that references it cannot ride the printer's
        // uniform-block test. No catalog function takes an array parameter today; one that starts
        // to needs an entry of its own rather than this shared one.
        *error = "MSL section, " + entry.name +
                 ": the translation references the array wrapper, which the assembling printer "
                 "pulls only for a uniform block that declares an array";
        return false;
      }
      if (name == entry.name) {
        found = true;
      }
      mslByName->emplace(name, block);
    }
    if (needsHelpers) {
      helperUsers->insert(entry.name);
    }
    if (!found) {
      *error = "MSL section, " + entry.name + ": the translated module lost the function";
      return false;
    }
  }
  for (const auto& name : catalogNames) {
    if (skipped->count(name) != 0) {
      continue;
    }
    if (mslByName->find(name) == mslByName->end()) {
      *error = "MSL section: '" + name + "' was never translated";
      return false;
    }
  }
  // The translator splits a sampler parameter into the texture and the sampler state, so a
  // function that reads a texture would need two arguments at every call site while the GLSL call
  // shape passes one. Each such function is renamed <name>Impl and a macro rejoins the pair.
  constexpr char MSL_TEXTURE_MARKER[] = "texture2d<float>";
  constexpr char MSL_TEXTURE_FAMILY[] = "texture2d";
  std::set<std::string> samplerFunctions = {};
  for (const auto& pair : *mslByName) {
    if (pair.second.find(MSL_TEXTURE_MARKER) != std::string::npos) {
      samplerFunctions.insert(pair.first);
    }
  }
  // The marker is spirv-cross's spelling, not ours. If a translation carries a texture but the
  // marker matched nothing, the translator's output changed shape and every sampler call site
  // would silently keep the single-argument form.
  if (samplerFunctions.empty()) {
    for (const auto& pair : *mslByName) {
      if (pair.second.find(MSL_TEXTURE_FAMILY) != std::string::npos) {
        *error = "MSL section, " + pair.first +
                 ": the translated function declares a texture but is not a sampler function; the "
                 "translator's texture spelling changed";
        return false;
      }
    }
  }
  for (const auto& name : samplerFunctions) {
    const std::string from = name + "(";
    const std::string to = name + "Impl(";
    for (auto& pair : *mslByName) {
      size_t offset = 0;
      while ((offset = pair.second.find(from, offset)) != std::string::npos) {
        // A whole identifier only: a longer name that merely ends with this one is another
        // function, and renaming it would break every call to it.
        const bool wholeWord =
            offset == 0 ||
            (std::isalnum(static_cast<unsigned char>(pair.second[offset - 1])) == 0 &&
             pair.second[offset - 1] != '_');
        if (!wholeWord) {
          offset += from.size();
          continue;
        }
        pair.second.replace(offset, from.size(), to);
        offset += to.size();
      }
    }
  }
  // The runtime needs the list to spell the call sites: a sampler function's name gains the Impl
  // suffix, and each sampler argument splits into the texture/sampler pair at the call.
  std::string samplerList = {};
  for (const auto& name : samplerFunctions) {
    if (!samplerList.empty()) {
      samplerList += ",";
    }
    samplerList += name;
  }
  mslByName->insert({"__msl_samplers__", samplerList});
  return true;
}

}  // namespace tgfx
