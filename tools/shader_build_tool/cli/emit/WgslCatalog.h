/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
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

namespace tgfx {

class StageCompiler;

/**
 * Translates the whole catalog to WGSL in one module and splits the result into entries: every
 * top-level declaration becomes an entry named after what it declares, and an entry's requires list
 * names every declaration its text mentions. A single module keeps one copy of every shared helper
 * and one numbering space for the temporaries Tint invents, so nothing needs deduplicating and two
 * entries can never disagree about a name.
 * @param entries         Every catalog entry.
 * @param compiler        The stage compiler the run caches every module in.
 * @param wgslByName      Receives the entry text by name.
 * @param requiresByName  Receives each entry's comma separated requires list by name.
 * @param error           Receives the failure reason.
 * @return                True when every catalog function became an entry.
 */
bool BuildCatalogWgsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                      std::map<std::string, std::string>* wgslByName,
                      std::map<std::string, std::string>* requiresByName, std::string* error);

}  // namespace tgfx
