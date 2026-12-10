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

#include <cstdint>
#include <string>
#include <vector>
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"

namespace tgfx {

/// One entry of a library section: three pool offsets. The source may be text or SPIR-V words;
/// sourceSize is authoritative either way.
struct LibrarySectionEntry {
  uint32_t name = 0;
  uint32_t source = 0;
  uint32_t sourceSize = 0;
  uint32_t requires = 0;
};

struct LibrarySection {
  ShaderLibraryLanguage language = ShaderLibraryLanguage::GLSL;
  std::string pool = {};
  std::vector<LibrarySectionEntry> entries = {};
};

/// Appends a little-endian 32-bit word.
void AppendU32(std::string* out, uint32_t value);

/// Appends a little-endian 64-bit word.
void AppendU64(std::string* out, uint64_t value);

/// Appends one name/source/requires triple. Every string is NUL terminated so the runtime resolves
/// it through the pool; the source's length, not its terminator, decides how much is read. Fails
/// without mutating the section when an offset, size or entry count cannot fit the format's 32-bit
/// fields.
bool AppendLibraryEntry(LibrarySection* section, const std::string& name, const std::string& source,
                        const std::string& requires, std::string* error);

}  // namespace tgfx
