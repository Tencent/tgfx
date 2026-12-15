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

#include <cstdint>
#include <string>
#include <vector>

namespace tgfx {

// The canonical form a catalog module is in before any translator reads it. Every language path
// compiles its catalog module, passes it through CanonicalizeCatalogModule, and translates the
// result, so a rule added here holds for every section at once.

/**
 * Brings a compiled catalog module into the canonical form every translator relies on: the module
 * is cleaned up with the translation pass set (inlining and dead-function elimination stay out:
 * the dummy entry calls the operators, and each function has to survive as the bundle's unit),
 * and the result still parses. The runtime's opcode table is a separate matter: only the modules
 * that reach the runtime linker are checked against it (CheckLinkableModule), because the WGSL
 * translation deliberately compiles combined sampler constructors the runtime never sees.
 * @param spirv  The module; replaced by its canonical form.
 * @param error  Receives the failure reason.
 * @return       True when the module was optimized and parses, or when no translator is built in.
 */
bool CanonicalizeCatalogModule(std::vector<uint32_t>* spirv, std::string* error);

/**
 * Fails unless the module parses. Every catalog module passes this before it is translated.
 * @param words  The module to check.
 * @param error  Receives the failure reason.
 * @return       True when the module's instructions parse.
 */
bool CheckCatalogModule(const std::vector<uint32_t>& words, std::string* error);

}  // namespace tgfx
