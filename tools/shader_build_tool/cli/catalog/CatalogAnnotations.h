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
#include "cli/catalog/CatalogEntry.h"

namespace tgfx {

/// Reads one annotated source file into a catalog entry: the //@function, //@op, //@frag and
/// //@vert lines are consumed, the build-tool pragmas are dropped and the remaining text is
/// compacted. Fails when the annotations disagree with the signature the file declares.
bool ParseAnnotatedFunction(const std::string& text, CatalogEntry* entry, std::string* error);

}  // namespace tgfx
