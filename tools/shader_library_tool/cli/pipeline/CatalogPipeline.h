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

#pragma once

#include <map>
#include <string>
#include <vector>
#include "cli/catalog/CatalogEntry.h"
#include "cli/pipeline/BlockLinker.h"
#include "cli/pipeline/TextLanguagePlan.h"

namespace tgfx {

class CatalogPipeline;

/// Compiles the catalog module as it stands, the path the languages that need no source
/// preparation share (MSL, HLSL and the SPIR-V section).
bool CompileRawCatalogModule(StageCompiler* compiler, ShaderStageType stageType,
                             const std::string& module, std::vector<uint32_t>* spirv,
                             std::string* error);

/**
 * Runs the text-language pipeline over the catalog. Every operator of the catalog is compiled and
 * translated in one module, so every shared helper and constant appears once and two entries never
 * disagree about a name. The translated text is cut into top-level blocks, each block becomes an
 * entry named after the declaration it carries, and each entry lists the entries its text
 * mentions. Entries the runtime never reaches are dropped, and every catalog operator must have
 * become an entry.
 *
 * The assembled module and its canonical SPIR-V are kept per define set, so the languages that
 * compile the same source (MSL and HLSL) assemble, compile and canonicalize once.
 */
class CatalogPipeline {
 public:
  bool validateStages(const std::vector<CatalogEntry>& entries, uint32_t targets,
                      std::string* error);
  CatalogPipeline(StageCompiler* compiler, const std::string& shaderDir);

  /**
   * Builds one text language's linked section.
   * @param entries  Every catalog entry.
   * @param plan     The language plan: translation, splitting, adapters and naming.
   * @param section  Receives the linked entries and their requires lists.
   * @param error    Receives the failure reason.
   * @return         True when every catalog function became an entry.
   */
  bool run(const std::vector<CatalogEntry>& entries, const TextLanguagePlan& plan,
           LinkedSection* section, std::string* error);

  /**
   * Hands back the canonical catalog module for one define set, assembling, compiling and
   * canonicalizing it when no section asked for it yet. The SPIR-V section slices its operator
   * modules out of it, so it shares the work the text sections do instead of compiling 146 wrappers
   * of its own.
   * @param entries  Every catalog entry.
   * @param defines  The defines the module is compiled with.
   * @param spirv    Receives the canonical module.
   * @param error    Receives the failure reason.
   * @return         True when the canonical module is available.
   */
  bool canonicalModule(const std::vector<CatalogEntry>& entries, const char* defines,
                       const std::vector<uint32_t>** spirv, std::string* error);

 private:
  bool ensureCanonical(const std::vector<CatalogEntry>& entries, const std::string& defines,
                       CatalogCompileFn compile, const std::vector<uint32_t>** spirv,
                       std::string* error);

  void resolveLocations(const std::vector<CatalogEntry>& entries, std::string* error) const;

  StageCompiler* compiler = nullptr;
  std::string shaderDir;
  std::map<std::string, std::string> modules = {};
  std::map<CatalogCompileFn, std::map<std::string, std::vector<uint32_t>>> canonicalModules = {};
};

}  // namespace tgfx
