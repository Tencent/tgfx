/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either
//  express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <string>
#include <vector>
#include "cli/emit/BundleSerialize.h"
#include "cli/emit/LibrarySection.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(BundleSerializeTest, RejectsAnUnknownLanguageSection) {
  std::vector<LibrarySection> sections = {};
  LibrarySection section = {};
  section.language = static_cast<ShaderLibraryLanguage>(99);
  sections.push_back(section);

  std::string bundle = {};
  std::string error = {};
  EXPECT_FALSE(SerializeBundle(sections, &bundle, &error));
  EXPECT_TRUE(bundle.empty());
  EXPECT_NE(error.find("invalid or repeated language"), std::string::npos) << error;
  EXPECT_EQ(ShaderLibraryLanguageMask(static_cast<ShaderLibraryLanguage>(99)), 0u);
}

TEST(BundleSerializeTest, RejectsARepeatedLanguageSection) {
  std::vector<LibrarySection> sections = {};
  sections.push_back({ShaderLibraryLanguage::GLSL, {}, {}});
  sections.push_back({ShaderLibraryLanguage::GLSL, {}, {}});

  std::string bundle = {};
  std::string error = {};
  EXPECT_FALSE(SerializeBundle(sections, &bundle, &error));
  EXPECT_TRUE(bundle.empty());
  EXPECT_NE(error.find("invalid or repeated language"), std::string::npos) << error;
}

TEST(BundleSerializeTest, WritesOneSectionWithItsLanguageMask) {
  std::vector<LibrarySection> sections = {};
  LibrarySection section = {};
  section.language = ShaderLibraryLanguage::MSL;
  std::string error = {};
  ASSERT_TRUE(
      AppendLibraryEntry(&section, "fn", "float fn(float value) { return value; }", "", &error))
      << error;
  sections.push_back(std::move(section));

  std::string bundle = {};
  ASSERT_TRUE(SerializeBundle(sections, &bundle, &error)) << error;
  ASSERT_GE(bundle.size(), static_cast<size_t>(SHADER_LIBRARY_BUNDLE_HEADER_SIZE));
  EXPECT_EQ(bundle.compare(0, sizeof(SHADER_LIBRARY_BUNDLE_MAGIC) - 1, SHADER_LIBRARY_BUNDLE_MAGIC),
            0);
  const auto* bytes = reinterpret_cast<const uint8_t*>(bundle.data());
  const auto readU32 = [bytes](size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) | (static_cast<uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<uint32_t>(bytes[offset + 3]) << 24);
  };
  EXPECT_EQ(readU32(16), 1u);
  EXPECT_EQ(readU32(20), ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL));
}

TEST(BundleSerializeTest, ChecksThePaddedSizeBeforeWriting) {
  std::vector<LibrarySection> sections(1);
  auto& section = sections.front();
  const size_t overhead = SHADER_LIBRARY_BUNDLE_HEADER_SIZE + SHADER_LIBRARY_BUNDLE_SECTION_SIZE +
                          SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE;
  std::string error = {};
  ASSERT_TRUE(AppendLibraryEntry(&section, "fn", "x", "", &error));
  section.pool.resize(SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE - overhead);
  std::string bundle = {};
  ASSERT_TRUE(SerializeBundle(sections, &bundle, &error)) << error;
  EXPECT_EQ(bundle.size(), SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE);
  section.pool.push_back('x');
  const auto originalSize = section.pool.size();
  bundle.clear();
  EXPECT_FALSE(SerializeBundle(sections, &bundle, &error));
  EXPECT_TRUE(bundle.empty());
  EXPECT_EQ(section.pool.size(), originalSize);
  EXPECT_NE(error.find(std::to_string(SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE + 4)),
            std::string::npos)
      << error;
}

}  // namespace tgfx
