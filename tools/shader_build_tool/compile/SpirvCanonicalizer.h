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

// The canonical form a catalog module is in before any backend reads it. Every language path
// passes its compiled module through this layer, so a rule added here holds for every section at
// once. The optimizer is the first rule; the module-shape rules join it as they appear.

/**
 * Cleans a module up before a translator reads it. Tint and SPIRV-Cross write what the module
 * carries, so a catalog module's leftovers would otherwise reach every shader a program links. The
 * passes match the library modules' minus inlining and dead-function elimination: a catalog
 * wrapper's entry calls the operator, and that function has to survive as the bundle's unit.
 * @param spirv  The module; replaced by its optimized form.
 * @param error  Receives the failure reason.
 * @return       True when the module was optimized, or when no translator is built in.
 */
bool OptimizeForTranslation(std::vector<uint32_t>* spirv, std::string* error);

}  // namespace tgfx
