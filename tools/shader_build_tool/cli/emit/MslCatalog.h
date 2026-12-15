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

#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/CatalogEntry.h"

namespace tgfx {

class StageCompiler;

/// Translates the whole catalog to MSL in one module and splits the result into entries: every
/// top-level declaration becomes an entry named after what it declares, and an entry's requires list
/// names every declaration its text mentions. arraySupport is the array wrapper type the assembling
/// printer pulls for a stage whose uniform block declares an array; it is the one block that travels
/// outside the requires graph, because the printer, not a function, is what references it.
bool BuildCatalogMsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                     std::map<std::string, std::string>* mslByName,
                     std::map<std::string, std::string>* requiresByName, std::string* arraySupport,
                     std::string* error);

}  // namespace tgfx
