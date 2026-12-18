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

#include <set>
#include <string>
#include <vector>
#include "cli/catalog/CatalogEntry.h"

namespace tgfx {

/// The comma separated dependency list the bundle stores beside a function.
std::string RequiresOf(const CatalogEntry& entry);

/// The dependency closure of one function, callees before callers.
bool CollectDependencyOrder(const std::vector<CatalogEntry>& entries, const CatalogEntry& entry,
                            std::set<std::string>* done, std::vector<const CatalogEntry*>* ordered,
                            std::string* error);

}  // namespace tgfx
