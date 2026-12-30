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
#include "cli/emit/BundleContainer.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

uint32_t ReadU32(const std::string& data, size_t offset) {
  return static_cast<uint32_t>(static_cast<unsigned char>(data[offset])) |
         (static_cast<uint32_t>(static_cast<unsigned char>(data[offset + 1])) << 8) |
         (static_cast<uint32_t>(static_cast<unsigned char>(data[offset + 2])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(data[offset + 3])) << 24);
}

std::string PayloadOf(const std::string& container) {
  return container.substr(SHADER_LIBRARY_CONTAINER_HEADER_SIZE);
}

}  // namespace

TEST(BundleContainerTest, StoresTheUnchangedBundleRaw) {
  const std::string bundle = "unchanged v3 bundle bytes";
  std::string container = {};
  std::string error = {};
  ASSERT_TRUE(PackBundleContainer(bundle, ShaderLibraryCompression::None, &container, &error))
      << error;
  ASSERT_EQ(container.size(), SHADER_LIBRARY_CONTAINER_HEADER_SIZE + bundle.size());
  EXPECT_EQ(container.compare(0, sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1,
                              SHADER_LIBRARY_CONTAINER_MAGIC),
            0);
  EXPECT_EQ(ReadU32(container, 8), SHADER_LIBRARY_CONTAINER_VERSION);
  EXPECT_EQ(ReadU32(container, 12), static_cast<uint32_t>(ShaderLibraryCompression::None));
  EXPECT_EQ(ReadU32(container, 16), bundle.size());
  EXPECT_EQ(ReadU32(container, 20), bundle.size());
  EXPECT_EQ(PayloadOf(container), bundle);
}

TEST(BundleContainerTest, StoresOneZlibPayloadWhenItShrinksTheBundle) {
  const std::string bundle(4096, 'a');
  std::string container = {};
  std::string error = {};
  if (!PackBundleContainer(bundle, ShaderLibraryCompression::Zlib, &container, &error)) {
    if (error.find("built without it") != std::string::npos) {
      GTEST_SKIP() << error;
    }
    FAIL() << error;
  }
  EXPECT_EQ(ReadU32(container, 12), static_cast<uint32_t>(ShaderLibraryCompression::Zlib));
  EXPECT_EQ(ReadU32(container, 20), bundle.size());
  EXPECT_LT(ReadU32(container, 16), bundle.size());
  EXPECT_EQ(container.size(), SHADER_LIBRARY_CONTAINER_HEADER_SIZE + ReadU32(container, 16));
}

TEST(BundleContainerTest, FallsBackToRawWhenCompressionDoesNotShrinkTheBundle) {
  const std::string bundle = "x";
  std::string container = {};
  std::string error = {};
  if (!PackBundleContainer(bundle, ShaderLibraryCompression::Zlib, &container, &error)) {
    if (error.find("built without it") != std::string::npos) {
      GTEST_SKIP() << error;
    }
    FAIL() << error;
  }
  EXPECT_EQ(ReadU32(container, 12), static_cast<uint32_t>(ShaderLibraryCompression::None));
  EXPECT_EQ(PayloadOf(container), bundle);
}

TEST(BundleContainerTest, RejectsAnUnknownCompression) {
  std::string container = {};
  std::string error = {};
  EXPECT_FALSE(
      PackBundleContainer("bundle", static_cast<ShaderLibraryCompression>(7), &container, &error));
  EXPECT_NE(error.find("unknown compression"), std::string::npos) << error;
}

TEST(BundleContainerTest, RejectsAnEmptyBundle) {
  std::string container = {};
  std::string error = {};
  EXPECT_FALSE(PackBundleContainer({}, ShaderLibraryCompression::None, &container, &error));
  EXPECT_NE(error.find("empty"), std::string::npos) << error;
}

TEST(BundleContainerTest, EnforcesTheUncompressedLimitBeforeCompression) {
  std::string bundle(SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE, 'x');
  for (auto compression : {ShaderLibraryCompression::None, ShaderLibraryCompression::Zlib}) {
    std::string container = {};
    std::string error = {};
    if (!PackBundleContainer(bundle, compression, &container, &error)) {
      ASSERT_EQ(compression, ShaderLibraryCompression::Zlib);
      ASSERT_NE(error.find("built without it"), std::string::npos) << error;
    }
    bundle.push_back('x');
    error.clear();
    EXPECT_FALSE(PackBundleContainer(bundle, compression, &container, &error));
    EXPECT_NE(error.find(std::to_string(bundle.size())), std::string::npos) << error;
    bundle.pop_back();
  }
}

}  // namespace tgfx
