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

#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/CatalogEntry.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"

namespace tgfx {

class StageCompiler;

/// What one translated catalog section needs from the shared walk: which language's translator
/// and block collector run, the prefix its errors carry, and the two MSL-only rules.
struct CatalogOptions {
  ShaderLibraryLanguage language = ShaderLibraryLanguage::MSL;
  /// The prefix every error of this section carries.
  const char* section = "";
  /// A block the section always carries ahead of its functions; null when it has none.
  const char* seedBlock = nullptr;
  /// Whether a translated function that references the array wrapper is an error.
  bool rejectArrayWrapperReference = false;
};

/// Translates every catalog function through SPIR-V and keys the result by name. Both the MSL and
/// the HLSL section run this walk, so a change to the dependency order, the module naming or the
/// coverage check lands in one place and the two sections cannot drift apart.
bool BuildTranslatedCatalog(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                            const CatalogOptions& options,
                            std::map<std::string, std::string>* byName, std::string* seedSupport,
                            std::string* helperSupport, std::set<std::string>* helperUsers,
                            std::string* error);

/**
 * Translates the whole catalog in one module and splits the result into entries: every top-level
 * declaration becomes an entry named after what it declares, and an entry's requires list names
 * every declaration its text mentions. A single module keeps one copy of every shared helper and one
 * numbering space for the temporaries a translator invents, so nothing needs deduplicating and two
 * entries can never disagree about a name.
 * @param entries         Every catalog entry.
 * @param compiler        The stage compiler the run caches every module in.
 * @param options         The section's language, error prefix and array-wrapper rule.
 * @param byName          Receives the entry text by name.
 * @param requiresByName  Receives each entry's comma separated requires list by name.
 * @param error           Receives the failure reason.
 * @return                True when every catalog function became an entry.
 */
bool BuildTranslatedCatalogOnce(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                                const CatalogOptions& options,
                                std::map<std::string, std::string>* byName,
                                std::map<std::string, std::string>* requiresByName,
                                std::string* error);

}  // namespace tgfx
