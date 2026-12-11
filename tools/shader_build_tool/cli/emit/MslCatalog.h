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

/// Translates every catalog function to MSL and keys the result by name: each function body stands
/// alone so the runtime assembles a shader the same way it assembles GLSL. The support text splits
/// in two, because the two halves answer different questions. arraySupport is the array wrapper
/// type: only a stage whose uniform block declares an array can reference it, so the assembling
/// printer pulls it on that test. helperSupport is the per-function helpers the translator emitted
/// (the GLSL mod() is the one that occurs): a function whose translation produced one cannot
/// compile without it, so helperUsers names those functions and the bundle records the dependency.
bool BuildCatalogMsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                     std::map<std::string, std::string>* mslByName, std::set<std::string>* skipped,
                     std::string* arraySupport, std::string* helperSupport,
                     std::set<std::string>* helperUsers, std::string* error);

}  // namespace tgfx
