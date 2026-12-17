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

#include <string>
#include <vector>
#include "cli/catalog/CatalogEntry.h"

namespace tgfx {

/// Reads every annotated function under <shaderDir>/fn and the coverage formulas under
/// <shaderDir>/geometry, resolves the call graph between them, rejects cycles and returns the
/// entries ordered by name so the bundle bytes do not depend on the file system's iteration order.
/// Shader sources carry no include guards: the linker merges blocks under the declared function
/// name and the runtime's appendFunction tracks an emitted set, so a repeated include duplicates
/// text instead of defining anything twice.
bool CollectCatalogEntries(const std::string& shaderDir, std::vector<CatalogEntry>* collected,
                           std::string* error);

}  // namespace tgfx
