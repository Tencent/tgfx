/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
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

#include <string>
#include <vector>
#include "cli/catalog/CatalogEntry.h"
#include "cli/catalog/OperatorSignature.h"
#include "cli/emit/LibrarySection.h"

namespace tgfx {

class CatalogPipeline;

/// Appends one linkable SPIR-V module per operator: the payload the Vulkan stitching route links
/// against the main it prints from the IR. Each module is one function sliced out of the canonical
/// catalog module and exported under its own name. Operators the route cannot call (builtin
/// wrappers with no module source, array-parameter forms) are skipped; a signature that cannot be
/// represented fails the build instead of silently shrinking the runtime's operator set.
bool AppendSpirvSection(const std::vector<CatalogEntry>& entries, CatalogPipeline* pipeline,
                        const std::vector<OperatorSignature>& signatures, LibrarySection* section,
                        std::string* error);

}  // namespace tgfx
