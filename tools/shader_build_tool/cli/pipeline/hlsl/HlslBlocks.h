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

namespace tgfx {

/// Cuts a translated module's leftover text into top-level definitions. A declaration without a
/// body is a module-local constant the dummy main used: its names are per-module, so it is dropped
/// rather than shared. Shared by the HLSL section (the MSL splitter predates it and keeps its own
/// copy).
bool SplitTopLevelBlocks(const std::string& body, std::vector<std::string>* blocks,
                         std::string* error);

/// Removes the Direct3D preamble, the entry wrapper and the module-level declarations, then cuts
/// the rest into top-level blocks. The functions the catalog declares are the only thing that
/// travels: the stage shell supplies the cbuffer, the sampler bindings and main, and the entry
/// wrapper's SPIRV_Cross structs would collide with them.
bool CollectHlslBlocks(const std::string& hlsl, std::vector<std::string>* blocks,
                       std::string* error);

}  // namespace tgfx
