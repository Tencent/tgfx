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

#include "cli/emit/LibrarySection.h"
#include <string>

namespace tgfx {

void AppendU32(std::string* out, uint32_t value) {
  out->push_back(static_cast<char>(value & 0xFFu));
  out->push_back(static_cast<char>((value >> 8) & 0xFFu));
  out->push_back(static_cast<char>((value >> 16) & 0xFFu));
  out->push_back(static_cast<char>((value >> 24) & 0xFFu));
}

void AppendU64(std::string* out, uint64_t value) {
  AppendU32(out, static_cast<uint32_t>(value & 0xFFFFFFFFu));
  AppendU32(out, static_cast<uint32_t>(value >> 32));
}

bool AppendLibraryEntry(LibrarySection* section, const std::string& name, const std::string& source,
                        const std::string& requires, std::string* error) {
  if (section == nullptr || error == nullptr) {
    return false;
  }
  const size_t appended = name.size() + source.size() + requires.size() + 3;
  if (section->entries.size() >= UINT32_MAX || section->pool.size() > UINT32_MAX ||
      appended > UINT32_MAX - section->pool.size()) {
    *error = "the shader library section does not fit the bundle format's 32-bit offsets";
    return false;
  }
  LibrarySectionEntry entry = {};
  entry.name = static_cast<uint32_t>(section->pool.size());
  section->pool += name;
  section->pool.push_back('\0');
  entry.source = static_cast<uint32_t>(section->pool.size());
  entry.sourceSize = static_cast<uint32_t>(source.size());
  section->pool += source;
  section->pool.push_back('\0');
  entry.requires = static_cast<uint32_t>(section->pool.size());
  section->pool += requires;
  section->pool.push_back('\0');
  section->entries.push_back(entry);
  return true;
}

}  // namespace tgfx
