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

#include "cli/emit/BundleSections.h"
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/CatalogScan.h"
#include "cli/catalog/CatalogSource.h"
#include "cli/catalog/Dependency.h"
#include "cli/catalog/OperatorSignature.h"
#include "cli/emit/HlslCatalog.h"
#include "cli/emit/MslCatalog.h"
#include "cli/emit/SpirvSection.h"
#include "cli/emit/WgslCatalog.h"
#include "cli/verify/SectionSelfCheck.h"
#include "compile/StageCompiler.h"

namespace tgfx {
namespace {

bool CatalogEntryNameLess(const CatalogEntry* left, const CatalogEntry* right) {
  return left->name < right->name;
}

}  // namespace

bool BuildLibrarySections(const std::string& shaderDir, StageCompiler* compiler, bool withGLSL,
                          bool withMSL, bool withWgsl, bool withHlsl, bool withSpirv,
                          std::vector<LibrarySection>* sections,
                          std::vector<OperatorSignature>* signatures, std::string* error) {
  if (!withGLSL && !withMSL && !withWgsl && !withHlsl && !withSpirv) {
    *error = "the shader library bundle requests no language section";
    return false;
  }
  std::vector<CatalogEntry> entries = {};
  if (!CollectCatalogEntries(shaderDir, &entries, error)) {
    return false;
  }
  std::vector<const CatalogEntry*> sorted = {};
  for (const auto& entry : entries) {
    sorted.push_back(&entry);
  }
  std::sort(sorted.begin(), sorted.end(), CatalogEntryNameLess);

  if (!CollectOperatorSignatures(entries, signatures, error)) {
    return false;
  }

  LibrarySection glsl = {};
  if (withGLSL) {
    glsl.language = ShaderLibraryLanguage::GLSL;
    glsl.entries.reserve(sorted.size());
    for (const CatalogEntry* entry : sorted) {
      const std::string source = ExpandWebGPUConditionals(entry->source);
      if (!AppendLibraryEntry(&glsl, entry->name, source, RequiresOf(*entry), error)) {
        return false;
      }
    }
  }

  LibrarySection msl = {};
  msl.language = ShaderLibraryLanguage::MSL;
  if (withMSL) {
    std::map<std::string, std::string> mslByName = {};
    std::string arraySupport = {};
    std::string helperSupport = {};
    std::set<std::string> helperUsers = {};
    if (!BuildCatalogMsl(entries, compiler, &mslByName, &arraySupport, &helperSupport, &helperUsers,
                         error)) {
      return false;
    }
    msl.entries.reserve(sorted.size() + 3);
    for (const CatalogEntry* entry : sorted) {
      const auto found = mslByName.find(entry->name);
      if (found == mslByName.end()) {
        *error = "MSL section: '" + entry->name + "' was never translated";
        return false;
      }
      // A function whose translation emitted a helper cannot compile without it, so its entry
      // records the dependency and the assembling shader pulls the helper ahead of the function.
      std::string requires = RequiresOf(*entry);
      if (helperUsers.count(entry->name) != 0) {
        requires += requires.empty() ? "" : ",";
        requires += "__msl_helpers__";
      }
      if (!AppendLibraryEntry(&msl, entry->name, found->second, requires, error)) {
        return false;
      }
    }
    // The support types the translator emitted travel once, under names no catalog function can
    // claim. The array wrapper has to precede the struct that declares an array uniform, so the
    // assembling printer pulls it on that test; the per-function helpers ride the requires edge
    // above and land ahead of the functions that need them.
    if (!AppendLibraryEntry(&msl, "__msl_array_support__", arraySupport, "", error)) {
      return false;
    }
    if (!helperSupport.empty() &&
        !AppendLibraryEntry(&msl, "__msl_helpers__", helperSupport, "", error)) {
      return false;
    }
  }

  LibrarySection wgsl = {};
  wgsl.language = ShaderLibraryLanguage::WGSL;
  if (withWgsl) {
    if (compiler == nullptr) {
      *error = "the WGSL section needs the stage compiler";
      return false;
    }
    std::map<std::string, std::string> wgslByName = {};
    std::map<std::string, std::string> wgslRequires = {};
    if (!BuildCatalogWgsl(entries, compiler, &wgslByName, &wgslRequires, error)) {
      return false;
    }
    wgsl.entries.reserve(wgslByName.size());
    for (const auto& [name, text] : wgslByName) {
      const auto requires = wgslRequires.find(name);
      if (!AppendLibraryEntry(&wgsl, name, text,
                              requires == wgslRequires.end() ? std::string() : requires->second,
                              error)) {
        return false;
      }
    }
    // The section is self-contained by construction: a shader that pulls one entry receives
    // everything that entry mentions and nothing else. The check fails the build if that ever stops
    // holding, instead of leaving a shader to compile against a name it does not carry.
    std::set<std::string> catalogNames = {};
    for (const auto& entry : entries) {
      catalogNames.insert(entry.name);
    }
    std::vector<SectionSelfCheckIssue> issues = {};
    if (!CheckSectionSelfConsistency(wgsl, catalogNames, &issues)) {
      *error = "the WGSL section is not self-contained: " + issues.front().entry + " " +
               issues.front().detail;
      return false;
    }
  }

  LibrarySection spirv = {};
  spirv.language = ShaderLibraryLanguage::SPIRV;
  if (withSpirv) {
    if (compiler == nullptr) {
      *error = "SPIR-V section: the build requested it without a stage compiler";
      return false;
    }
    if (!AppendSpirvSection(shaderDir, compiler, *signatures, &spirv, error)) {
      return false;
    }
  }

  LibrarySection hlsl = {};
  hlsl.language = ShaderLibraryLanguage::HLSL;
  if (withHlsl) {
    if (compiler == nullptr) {
      *error = "the HLSL section needs the stage compiler";
      return false;
    }
    std::map<std::string, std::string> hlslByName = {};
    std::string hlslSupport = {};
    if (!BuildCatalogHlsl(entries, compiler, &hlslByName, &hlslSupport, error)) {
      return false;
    }
    hlsl.entries.reserve(sorted.size() + 1);
    for (const CatalogEntry* entry : sorted) {
      const auto found = hlslByName.find(entry->name);
      if (found == hlslByName.end()) {
        *error = "HLSL section: '" + entry->name + "' was never translated";
        return false;
      }
      if (!AppendLibraryEntry(&hlsl, entry->name, found->second, RequiresOf(*entry), error)) {
        return false;
      }
    }
    if (!AppendLibraryEntry(&hlsl, "__hlsl_support__", hlslSupport, "", error)) {
      return false;
    }
  }

  if (withGLSL) {
    sections->push_back(std::move(glsl));
  }
  if (withMSL) {
    sections->push_back(std::move(msl));
  }
  if (withWgsl) {
    sections->push_back(std::move(wgsl));
  }
  if (withHlsl) {
    sections->push_back(std::move(hlsl));
  }
  if (withSpirv) {
    sections->push_back(std::move(spirv));
  }
  // An entry without text would let the runtime assemble a call the driver can never resolve, and
  // the failure would surface as an undefined function long after this build. Every entry carries
  // a body: the two OpenGL-only readers are left out of the sections instead of stored empty.
  for (const auto& section : *sections) {
    for (const auto& entry : section.entries) {
      if (entry.sourceSize == 0) {
        *error = "the shader library bundle has an empty function in section " +
                 std::to_string(static_cast<uint32_t>(section.language));
        return false;
      }
    }
  }
  return true;
}

}  // namespace tgfx
