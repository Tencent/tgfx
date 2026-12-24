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

/// Add the original line and a caret to a line-numbered catalog diagnostic.
std::string CatalogDiagnostic(const std::string& path, const std::string& diagnostic);

/// Bind all functions under fn/ and geometry/ before pruning helpers unreachable from operators.
/// Entries are sorted by link name independently of filesystem iteration order. The warnings it
/// collects name the pruned helpers; a caller that does not render them passes nullptr.
bool CollectCatalogEntries(const std::string& shaderDir, std::vector<CatalogEntry>* collected,
                           std::string* error, std::vector<std::string>* warnings);

}  // namespace tgfx
