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

namespace tgfx {

/// Tint stamps a parameter-type suffix on every function name (WGSL has no overloading), so the
/// sliced name no longer matches the catalog name the runtime asks for. The suffix is stripped by
/// matching the longest known catalog or dependency name that prefixes it.
std::string WgslBaseName(const std::string& raw, const std::set<std::string>& known);

/// Renames whole words. A nonzero parameterBody restricts renaming to parameter uses in the
/// function body and leaves member accesses intact.
void RenameWgslWords(std::string* text, const std::map<std::string, std::string>& renames,
                     size_t parameterBody = 0);

/// Tint spells every non-entry parameter as a function pointer. The runtime call sites pass values
/// (the GLSL sources declare plain `in` parameters), so the pointer wrapper is removed together
/// with its dereference and address-of forms. A function with real `out` parameters cannot be
/// repaired this way: the writes would land on the removed copies, so shaders that need more than
/// one result return a struct instead.
bool StripWgslPointers(std::string* text, std::string* error);

/// The name a top-level WGSL block declares, or an empty string for a block that declares no name
/// (a module directive such as `diagnostic(...)`).
std::string WgslDeclaredName(const std::string& block);

}  // namespace tgfx
