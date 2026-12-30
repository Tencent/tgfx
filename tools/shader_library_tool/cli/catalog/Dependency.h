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

/// Binds the catalog's calls to its declarations, orders the entries and prunes the helpers no
/// operator reaches. The warnings it collects name every pruned helper; a caller that does not
/// render them passes nullptr.
bool BindDependencies(std::vector<CatalogEntry>* entries, std::string* error,
                      std::vector<std::string>* warnings);
/// Restrict a bound catalog to operators affected by a snippet and all their dependencies.
bool SelectAffectedOperators(std::vector<CatalogEntry>* entries, const std::string& file,
                             std::string* error);

std::string RequiresOf(const std::vector<CatalogEntry>& entries, const CatalogEntry& entry);

}  // namespace tgfx
