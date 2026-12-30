/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file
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
 * One instance serves one catalog. MSL, HLSL and SPIR-V share the raw compile path.
 * WGSL preprocesses and splits samplers before compilation and keeps its own canonical module.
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

  /// The SPIR-V section slices operators from the same canonical module as MSL and HLSL.
  bool canonicalModule(const std::vector<CatalogEntry>& entries,
                       const std::vector<uint32_t>** spirv, std::string* error);

 private:
  bool ensureCanonical(const std::vector<CatalogEntry>& entries, CatalogCompileFn compile,
                       const std::vector<uint32_t>** spirv, std::string* error);

  void resolveLocations(const std::vector<CatalogEntry>& entries, std::string* error) const;

  StageCompiler* compiler = nullptr;
  std::string shaderDir;
  std::string catalogSource;
  std::map<CatalogCompileFn, std::vector<uint32_t>> canonicalModules = {};
};

}  // namespace tgfx
