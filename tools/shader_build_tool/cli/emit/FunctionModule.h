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

/// One function's whole GLSL module: the dependency closure, the function and a main that calls
/// it, so the compiler keeps the function and the translator sees everything it reaches. The
/// defines are prepended after the version line, so a caller can select a conditional branch the
/// catalog sources carry before the translator preprocesses them.
std::string BuildFunctionModuleGLSL(const CatalogEntry& entry,
                                    const std::vector<const CatalogEntry*>& ordered,
                                    const std::string& defines, std::string* error);

/**
 * The one module the whole catalog is translated in: every source once in dependency order, the
 * dummy samplers the calls need, and a main that calls each function inside its own block. A single
 * module keeps one copy of every shared helper and one numbering space for the temporaries a
 * translator invents, so the translated text splits into entries that never collide and never need
 * deduplicating.
 * @param entries  Every catalog entry, operators and helpers alike.
 * @param defines  The defines the language needs, prepended after the version line.
 * @param error    Receives the failure reason.
 * @return         The module's GLSL text, or empty on failure.
 */
std::string BuildCatalogModuleGLSL(const std::vector<CatalogEntry>& entries,
                                   const std::string& defines, std::string* error);

}  // namespace tgfx
