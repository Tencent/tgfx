///////////////////////////////////////////////////////////////////////////////////////////////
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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <cstdint>
#include <string>
#include <vector>
#include "ScratchDir.h"
#include "cli/emit/BundleContainer.h"
#include "cli/emit/BundleSerialize.h"
#include "cli/emit/LibrarySection.h"
#include "cli/verify/BundleVerifier.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

std::string MakeInnerBundle(ShaderLibraryLanguage language = ShaderLibraryLanguage::MSL) {
  std::vector<LibrarySection> sections = {};
  LibrarySection section = {};
  section.language = language;
  std::string error = {};
  if (!AppendLibraryEntry(&section, "fn", "float fn(float value) { return value; }", "", &error)) {
    return {};
  }
  sections.push_back(std::move(section));
  std::string bundle = {};
  if (!SerializeBundle(sections, &bundle, &error)) {
    return {};
  }
  return bundle;
}

bool MakeContainer(ShaderLibraryCompression compression, std::string* container,
                   std::string* error) {
  return PackBundleContainer(MakeInnerBundle(), compression, container, error);
}

void PutU32(std::string* data, size_t offset, uint32_t value) {
  for (size_t index = 0; index < sizeof(uint32_t); ++index) {
    (*data)[offset + index] = static_cast<char>((value >> (index * 8)) & 0xFFu);
  }
}

void ExpectRejectedEntry(ShaderLibraryLanguage language, const std::string& source,
                         const std::string& dependencies, const std::string& diagnostic) {
  ScratchDir scratch("bundle_verify_entry");
  std::vector<LibrarySection> sections(1);
  sections.front().language = language;
  std::string error = {};
  // A three-character name puts the payload on a word boundary.
  ASSERT_TRUE(AppendLibraryEntry(&sections.front(), "abc", source, dependencies, &error)) << error;
  std::string bundle = {};
  ASSERT_TRUE(SerializeBundle(sections, &bundle, &error)) << error;
  std::string container = {};
  ASSERT_TRUE(PackBundleContainer(bundle, ShaderLibraryCompression::None, &container, &error))
      << error;
  scratch.write("shader_library.bundle", container);
  BundleReport report = {};
  EXPECT_FALSE(
      VerifyShaderLibraryBundle(scratch.dir() + "/shader_library.bundle", 0, &report, &error));
  EXPECT_NE(error.find(diagnostic), std::string::npos) << error;
}

}  // namespace

TEST(BundleVerifierTest, VerifiesARawContainerAndItsExactLanguage) {
  ScratchDir scratch("bundle_verify_raw");
  std::string container = {};
  std::string error = {};
  ASSERT_TRUE(MakeContainer(ShaderLibraryCompression::None, &container, &error)) << error;
  const auto path = scratch.dir() + "/shader_library.bundle";
  scratch.write("shader_library.bundle", container);

  BundleReport report = {};
  ASSERT_TRUE(VerifyShaderLibraryBundle(path, LanguageBit("msl"), &report, &error)) << error;
  EXPECT_EQ(report.compression, ShaderLibraryCompression::None);
  EXPECT_EQ(report.containerBytes, container.size());
  EXPECT_EQ(report.uncompressedBytes, container.size() - SHADER_LIBRARY_CONTAINER_HEADER_SIZE);
  ASSERT_EQ(report.sections.size(), 1u);
  EXPECT_EQ(report.sections[0].language, ShaderLibraryLanguage::MSL);
  EXPECT_EQ(report.sections[0].functionCount, 1u);
  EXPECT_NE(BundleReportText(report).find("container="), std::string::npos);
  EXPECT_NE(BundleReportJSON(report).find("\"containerCompression\": \"none\""), std::string::npos);
}

TEST(BundleVerifierTest, VerifiesAZlibContainer) {
  ScratchDir scratch("bundle_verify_zlib");
  std::string container = {};
  std::string error = {};
  if (!MakeContainer(ShaderLibraryCompression::Zlib, &container, &error)) {
    if (error.find("built without it") != std::string::npos) {
      GTEST_SKIP() << error;
    }
    FAIL() << error;
  }
  const auto path = scratch.dir() + "/shader_library.bundle";
  scratch.write("shader_library.bundle", container);

  BundleReport report = {};
  ASSERT_TRUE(VerifyShaderLibraryBundle(path, LanguageBit("msl"), &report, &error)) << error;
  EXPECT_EQ(report.compression, ShaderLibraryCompression::Zlib);
  EXPECT_LT(report.storedBytes, report.uncompressedBytes);
}

TEST(BundleVerifierTest, RejectsACorruptZlibPayload) {
  ScratchDir scratch("bundle_verify_zlib_corrupt");
  std::string container = {};
  std::string error = {};
  if (!MakeContainer(ShaderLibraryCompression::Zlib, &container, &error)) {
    if (error.find("built without it") != std::string::npos) {
      GTEST_SKIP() << error;
    }
    FAIL() << error;
  }
  container.back() ^= 0x01;
  const auto path = scratch.dir() + "/shader_library.bundle";
  scratch.write("shader_library.bundle", container);

  BundleReport report = {};
  EXPECT_FALSE(VerifyShaderLibraryBundle(path, LanguageBit("msl"), &report, &error));
  EXPECT_NE(error.find("zlib"), std::string::npos) << error;
}

TEST(BundleVerifierTest, RejectsTrailingBytesAfterTheZlibPayload) {
  ScratchDir scratch("bundle_verify_zlib_trailing");
  std::string container = {};
  std::string error = {};
  if (!MakeContainer(ShaderLibraryCompression::Zlib, &container, &error)) {
    if (error.find("built without it") != std::string::npos) {
      GTEST_SKIP() << error;
    }
    FAIL() << error;
  }
  container.push_back('\0');
  PutU32(&container, 16,
         static_cast<uint32_t>(container.size() - SHADER_LIBRARY_CONTAINER_HEADER_SIZE));
  const auto path = scratch.dir() + "/shader_library.bundle";
  scratch.write("shader_library.bundle", container);

  BundleReport report = {};
  EXPECT_FALSE(VerifyShaderLibraryBundle(path, LanguageBit("msl"), &report, &error));
  EXPECT_NE(error.find("trailing bytes"), std::string::npos) << error;
}

TEST(BundleVerifierTest, RejectsAnUnexpectedLanguageSet) {
  ScratchDir scratch("bundle_verify_language");
  std::string container = {};
  std::string error = {};
  ASSERT_TRUE(MakeContainer(ShaderLibraryCompression::None, &container, &error)) << error;
  const auto path = scratch.dir() + "/shader_library.bundle";
  scratch.write("shader_library.bundle", container);

  BundleReport report = {};
  EXPECT_FALSE(VerifyShaderLibraryBundle(path, LanguageBit("glsl"), &report, &error));
  EXPECT_NE(error.find("expected languages"), std::string::npos) << error;
}

TEST(BundleVerifierTest, RejectsAnEditedInnerPayload) {
  ScratchDir scratch("bundle_verify_digest");
  std::string container = {};
  std::string error = {};
  ASSERT_TRUE(MakeContainer(ShaderLibraryCompression::None, &container, &error)) << error;
  container.back() ^= 0x01;
  const auto path = scratch.dir() + "/shader_library.bundle";
  scratch.write("shader_library.bundle", container);

  BundleReport report = {};
  EXPECT_FALSE(VerifyShaderLibraryBundle(path, {}, &report, &error));
  EXPECT_NE(error.find("digest"), std::string::npos) << error;
}

TEST(BundleVerifierTest, RejectsATruncatedContainer) {
  ScratchDir scratch("bundle_verify_truncated");
  std::string container = {};
  std::string error = {};
  ASSERT_TRUE(MakeContainer(ShaderLibraryCompression::None, &container, &error)) << error;
  container.resize(SHADER_LIBRARY_CONTAINER_HEADER_SIZE - 1);
  const auto path = scratch.dir() + "/shader_library.bundle";
  scratch.write("shader_library.bundle", container);

  BundleReport report = {};
  EXPECT_FALSE(VerifyShaderLibraryBundle(path, {}, &report, &error));
  EXPECT_NE(error.find("truncated"), std::string::npos) << error;
}

TEST(BundleVerifierTest, RejectsAnUnknownContainerCompression) {
  ScratchDir scratch("bundle_verify_compression");
  std::string container = {};
  std::string error = {};
  ASSERT_TRUE(MakeContainer(ShaderLibraryCompression::None, &container, &error)) << error;
  container[12] = 7;
  const auto path = scratch.dir() + "/shader_library.bundle";
  scratch.write("shader_library.bundle", container);

  BundleReport report = {};
  EXPECT_FALSE(VerifyShaderLibraryBundle(path, {}, &report, &error));
  EXPECT_NE(error.find("unknown compression"), std::string::npos) << error;
}

TEST(BundleVerifierTest, RejectsEmptyTextAndInvalidDependenciesWithValidDigests) {
  const auto language = ShaderLibraryLanguage::GLSL;
  ExpectRejectedEntry(language, "", "", "empty");
  ExpectRejectedEntry(language, "void abc() {}", "missing", "unknown dependency");
  ExpectRejectedEntry(language, "void abc() {}", "abc,", "empty dependency");
  ExpectRejectedEntry(language, "void abc() {}", "abc", "cycle");
}

TEST(BundleVerifierTest, RejectsInvalidSpirvModulesWithValidDigests) {
  const auto language = ShaderLibraryLanguage::SPIRV;
  std::string module = {};
  AppendU32(&module, 0x07230203u);
  module.resize(5 * sizeof(uint32_t));
  ExpectRejectedEntry(language, module, "", "size");
  module.push_back('x');
  ExpectRejectedEntry(language, module, "", "size");
  module.resize(6 * sizeof(uint32_t));
  PutU32(&module, 0, 0);
  ExpectRejectedEntry(language, module, "", "magic");
}

}  // namespace tgfx
