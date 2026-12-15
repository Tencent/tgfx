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
#include <map>
#include <string>
#include "cli/emit/TranslatedCatalog.h"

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
        *error = "MSL section, " + pair.first +
                 ": the translated function declares a texture but is not a sampler function; the "
                 "translator's texture spelling changed";
        return false;
      }
    }
  }
  return true;
}

bool BuildCatalogMsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                     std::map<std::string, std::string>* mslByName,
                     std::map<std::string, std::string>* requiresByName, std::string* arraySupport,
                     std::string* error) {
  CatalogOptions options = {};
  options.language = ShaderLibraryLanguage::MSL;
  options.section = "MSL section";
  options.rejectArrayWrapperReference = true;
  if (!BuildTranslatedCatalogOnce(entries, compiler, options, mslByName, requiresByName, error)) {
    return false;
  }
  // The wrapper rides outside the requires graph: the assembling printer, not a function, is what
  // references it, and it pulls the entry only for a stage whose uniform block declares an array.
  *arraySupport = SPV_UNSAFE_ARRAY_BLOCK;
  return ValidateMslTextureMarkers(*mslByName, error);
}

}  // namespace tgfx
