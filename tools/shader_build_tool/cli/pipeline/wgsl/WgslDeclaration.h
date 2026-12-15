/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>

namespace tgfx {

/// The name a top-level WGSL block declares, or an empty string for a block that declares no name
/// (a module directive such as `diagnostic(...)`).
std::string WgslDeclaredName(const std::string& block);

/// Whether the source mentions the name as a whole word. A name that only appears as part of a
/// longer identifier does not count.
bool WgslMentions(const std::string& source, const std::string& name);

}  // namespace tgfx
