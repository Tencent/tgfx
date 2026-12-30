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

/// Cuts the Tint output into top-level blocks: functions go to the caller keyed by name, every other
/// top-level declaration (structs, constants, binding variables) joins the shared support list. The
/// dummy entry function is dropped.
bool CollectWgslBlocks(const std::string& wgsl, std::vector<std::string>* functions,
                       std::vector<std::string>* supportBlocks, std::string* error);

}  // namespace tgfx
