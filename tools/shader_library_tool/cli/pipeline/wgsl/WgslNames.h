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

namespace tgfx {

/// WGSL reserves a set of words a GLSL parameter may be spelled with (a matrix helper's `from`,
/// for example). A parameter spelled with one of them takes a trailing underscore in its signature,
/// and the body's reads follow the same spelling. Parameters themselves stay immutable: the
/// canonical module has already moved every write into a local.
void RenameWgslReservedParameters(std::string* block);

}  // namespace tgfx
