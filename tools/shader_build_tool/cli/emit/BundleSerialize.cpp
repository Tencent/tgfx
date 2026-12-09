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

#include "cli/emit/BundleSerialize.h"
#include <cstdint>
#include <string>
#include <vector>
#include "cli/emit/LibrarySection.h"

namespace tgfx {
namespace {

void MixBytes(uint64_t* hash, const char* data, size_t size) {
  for (size_t index = 0; index < size; ++index) {
    *hash ^= static_cast<uint64_t>(static_cast<unsigned char>(data[index]));
    *hash *= SHADER_LIBRARY_BUNDLE_DIGEST_PRIME;
  }
}

// The digest covers every section — all the function tables and all the language pools — with its
// own eight bytes left out. Hashing one pool left the rest of the bundle unverified, and an
// embedded copy that drifted from the generated file went unnoticed.
uint64_t HashBundle(const std::string& bundle) {
  uint64_t hash = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET_BASIS;
  const size_t digestEnd = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET + SHADER_LIBRARY_BUNDLE_DIGEST_SIZE;
  MixBytes(&hash, bundle.data(), SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET);
  MixBytes(&hash, bundle.data() + digestEnd, bundle.size() - digestEnd);
  return hash;
}

}  // namespace

void SerializeBundle(std::vector<LibrarySection>& sections, std::string* bundle) {
  const uint32_t sectionCount = static_cast<uint32_t>(sections.size());
  std::vector<uint32_t> entryOffsets(sectionCount);
  std::vector<uint32_t> poolOffsets(sectionCount);
  for (auto& section : sections) {
    // Each pool starts where the previous one ends, so one pool of any length would drag every
    // later pool off the word boundary, and the loader hands the SPIR-V bytes to the linker as
    // uint32_t words in place. Padded here so every pool offset computed below stays aligned.
    while (section.pool.size() % sizeof(uint32_t) != 0) {
      section.pool.push_back('\0');
    }
  }
  uint32_t cursor =
      SHADER_LIBRARY_BUNDLE_HEADER_SIZE + sectionCount * SHADER_LIBRARY_BUNDLE_SECTION_SIZE;
  for (size_t index = 0; index < sections.size(); ++index) {
    entryOffsets[index] = cursor;
    cursor +=
        static_cast<uint32_t>(sections[index].entries.size() * SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE);
    poolOffsets[index] = cursor;
    cursor += static_cast<uint32_t>(sections[index].pool.size());
  }
  std::string out = {};
  out.append(SHADER_LIBRARY_BUNDLE_MAGIC, sizeof(SHADER_LIBRARY_BUNDLE_MAGIC) - 1);
  AppendU32(&out, SHADER_LIBRARY_BUNDLE_VERSION);
  AppendU32(&out, SHADER_LIBRARY_BUNDLE_HEADER_SIZE);
  AppendU32(&out, sectionCount);
  uint32_t languageMask = 0;
  for (const auto& section : sections) {
    languageMask |= ShaderLibraryLanguageMask(section.language);
  }
  AppendU32(&out, languageMask);
  // A placeholder: the digest covers the sections written below, so it is filled in afterwards.
  AppendU64(&out, 0);
  for (size_t index = 0; index < sections.size(); ++index) {
    const auto& section = sections[index];
    AppendU32(&out, static_cast<uint32_t>(section.language));
    AppendU32(&out, static_cast<uint32_t>(section.entries.size()));
    AppendU32(&out, entryOffsets[index]);
    AppendU32(&out, poolOffsets[index]);
    AppendU32(&out, static_cast<uint32_t>(section.pool.size()));
    AppendU32(&out, 0);
  }
  // Each section's entry table is followed by its own pool, matching the offsets computed above;
  // writing every table first and every pool afterwards would desynchronize the second section's
  // declared offsets from the bytes on disk.
  for (const auto& section : sections) {
    for (const auto& entry : section.entries) {
      AppendU32(&out, entry.name);
      AppendU32(&out, entry.source);
      AppendU32(&out, entry.sourceSize);
      AppendU32(&out, entry.requires);
    }
    out += section.pool;
  }
  const uint64_t digest = HashBundle(out);
  for (size_t index = 0; index < SHADER_LIBRARY_BUNDLE_DIGEST_SIZE; ++index) {
    out[SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET + index] =
        static_cast<char>((digest >> (index * 8)) & 0xFFull);
  }
  *bundle = std::move(out);
}

}  // namespace tgfx
