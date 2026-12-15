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
#include "cli/emit/SpirvSection.h"
#include "cli/pipeline/CatalogPipeline.h"
#include "cli/pipeline/HlslLanguagePlan.h"
#include "cli/pipeline/MslLanguagePlan.h"
#include "cli/pipeline/WgslLanguagePlan.h"
#include "cli/verify/SectionSelfCheck.h"
#include "compile/StageCompiler.h"

namespace tgfx {
namespace {

bool CatalogEntryNameLess(const CatalogEntry* left, const CatalogEntry* right) {
  return left->name < right->name;
}

/// Builds one text language's section: links the catalog through the plan, appends the plan's
/// constant entry when it carries one, and runs the self-consistency gate over the section. A
/// shader that pulls one entry receives everything that entry mentions and nothing else; the gate
/// fails the build if that ever stops holding.
bool BuildTextLanguageSection(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                              CatalogPipeline* pipeline, const TextLanguagePlan& plan,
                              const std::set<std::string>& catalogNames, LibrarySection* section,
                              std::string* error) {
  if (compiler == nullptr) {
    *error = std::string("the ") + plan.section + " needs the stage compiler";
    return false;
  }
  LinkedSection linked = {};
  if (!pipeline->run(entries, plan, &linked, error)) {
    return false;
  }
  section->language = plan.language;
  const bool hasConstantEntry = plan.constantEntryName != nullptr;
  section->entries.reserve(linked.entries.size() + (hasConstantEntry ? 1 : 0));
  for (const auto& [name, text] : linked.entries) {
    const auto requires = linked.requires.find(name);
    const std::string list = requires == linked.requires.end() ? std::string() : requires->second;
    if (!AppendLibraryEntry(section, name, text, list, error)) {
      return false;
    }
  }
  if (hasConstantEntry) {
    // The constant entry sits outside the requires graph: the assembling printer, not a function,
    // is what pulls it (MSL's array wrapper, for a stage whose uniform block declares an array).
    if (!AppendLibraryEntry(section, plan.constantEntryName, plan.constantEntryText, "", error)) {
      return false;
    }
  }
  std::set<std::string> roots = catalogNames;
  if (hasConstantEntry) {
    roots.insert(plan.constantEntryName);
  }
  std::vector<SectionSelfCheckIssue> issues = {};
  if (!CheckSectionSelfConsistency(*section, roots, &issues)) {
    *error = std::string("the ") + plan.section +
             " is not self-contained: " + issues.front().entry + " " + issues.front().detail;
    return false;
  }
  return true;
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
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }
  // One pipeline for every text section: the languages that share a define set also share the
  // assembled module and its canonical SPIR-V.
  CatalogPipeline pipeline(compiler);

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
  if (withMSL) {
    if (!BuildTextLanguageSection(entries, compiler, &pipeline, MslLanguagePlan(), catalogNames,
                                  &msl, error)) {
      return false;
    }
  }

  LibrarySection wgsl = {};
  if (withWgsl) {
    if (!BuildTextLanguageSection(entries, compiler, &pipeline, WgslLanguagePlan(), catalogNames,
                                  &wgsl, error)) {
      return false;
    }
  }

  LibrarySection hlsl = {};
  if (withHlsl) {
    if (!BuildTextLanguageSection(entries, compiler, &pipeline, HlslLanguagePlan(), catalogNames,
                                  &hlsl, error)) {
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
