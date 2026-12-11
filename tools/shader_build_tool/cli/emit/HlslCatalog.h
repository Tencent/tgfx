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

/// Translates every catalog function to HLSL, keyed by the name the GLSL source declares. The walk
/// is the MSL section's (each function wrapped in a complete shader, compiled and translated), with
/// the HLSL writer in place of the MSL one. The skip list is the MSL one: the rect and external
/// samplers and the entry-coupled readers have no Direct3D form either.
bool BuildCatalogHlsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                      std::map<std::string, std::string>* hlslByName,
                      std::set<std::string>* skipped, std::string* support, std::string* error);

}  // namespace tgfx
