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
#include <set>
#include <string>
#include <vector>

namespace tgfx {
/// Direct users of implicit LOD or derivatives in an unoptimized shaderc module.
std::set<std::string> UniformExecutionFunctions(const std::vector<uint32_t>& words);

/**
 * Slices one function out of the canonical catalog module into a module of its own: the function,
 * everything it reaches (types, constants, decorations and the functions it calls) and the global
 * declarations every module carries. The dummy entry, the debug names and everything the function
 * does not reach stay out, and the function gains the Export linkage decoration the runtime linker
 * matches on. The slice still calls its helpers; the caller's optimizer pass then inlines them and
 * drops what nothing reaches.
 * @param canonical     The canonical catalog module.
 * @param functionName  The function to export; its name is the string the export carries.
 * @param error         Receives the failure reason.
 * @return              The sliced module, or empty on failure.
 */
std::vector<uint32_t> SliceSpirvFunction(const std::vector<uint32_t>& canonical,
                                         const char* functionName, std::string* error);

}  // namespace tgfx
