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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <array>
#include <cstring>
#include <vector>
#include "gpu/UniformData.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(UniformDataTest, WritesPaddedMatrixColumnsBetweenSentinels) {
  ProgramIRBuilder builder;
  builder.AddUniform({"before", SLType::Float, Precision::High, ShaderStage::Fragment, 1});
  builder.AddUniform({"matrix", SLType::Float3x3, Precision::High, ShaderStage::Fragment, 1});
  builder.AddUniform({"after", SLType::Float, Precision::High, ShaderStage::Fragment, 1});
  ASSERT_FALSE(builder.Failed());
  auto data = UniformData::Make(builder.Interface(), ShaderStage::Fragment);
  ASSERT_NE(data, nullptr);
  ASSERT_EQ(data->size(), 80u);
  ASSERT_EQ(Std140LayoutOf(SLType::Float3x3).matrixStride, 16u);
  std::array<float, 20> buffer = {};
  data->setBuffer(buffer.data());
  data->setData("before", -1.f);
  data->setData("after", 42.f);
  data->setData("matrix", Matrix::MakeAll(1, 2, 3, 4, 5, 6, 7, 8, 9));
  ASSERT_FALSE(data->hasUploadError());
  const std::array<float, 20> expected = {-1, 0, 0, 0, 1, 4, 7,  0, 2, 5,
                                          8,  0, 3, 6, 9, 0, 42, 0, 0, 0};
  EXPECT_EQ(buffer, expected);
}

TEST(UniformDataTest, EmptyInterfaceHasNoBlock) {
  const InterfaceIR interface = {};
  EXPECT_EQ(UniformData::Make(interface, ShaderStage::Vertex), nullptr);
  EXPECT_EQ(UniformData::Make(interface, ShaderStage::Fragment), nullptr);
}

TEST(UniformDataTest, CopiesTheIROffsetsAndSizes) {
  ProgramIRBuilder builder = {};
  ASSERT_NE(
      builder.AddUniform({"scalar", SLType::Float, Precision::Default, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"vector3", SLType::Float3, Precision::Default, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"vector4", SLType::Float4, Precision::Default, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"kernel", SLType::Float4, Precision::Default, ShaderStage::Fragment, 2}),
      INVALID_VALUE_ID);

  auto data = UniformData::Make(builder.IR().interface, ShaderStage::Fragment);
  ASSERT_NE(data, nullptr);
  EXPECT_EQ(data->size(), 80u);
  // The fragment stage carries no vertex block.
  EXPECT_EQ(UniformData::Make(builder.IR().interface, ShaderStage::Vertex), nullptr);

  std::vector<uint8_t> buffer(data->size(), 0);
  data->setBuffer(buffer.data());

  const float scalar = 1.5f;
  const std::array<float, 3> vector3 = {1.0f, 2.0f, 3.0f};
  const std::array<float, 8> kernel = {0.0f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f};
  data->setData("scalar", scalar);
  data->setData("vector3", vector3);
  data->setData("kernel", kernel);

  EXPECT_EQ(std::memcmp(buffer.data() + 0, &scalar, sizeof(scalar)), 0);
  EXPECT_EQ(std::memcmp(buffer.data() + 16, vector3.data(), sizeof(float) * 3), 0);
  EXPECT_EQ(std::memcmp(buffer.data() + 48, kernel.data(), sizeof(float) * 8), 0);
}

// A block that was never mapped has no writable backing store: the write must be recorded as an
// upload error instead of going through a null pointer, and the caller skips the draw.
TEST(UniformDataTest, WritingWithoutABackingStoreIsAnUploadError) {
  ProgramIRBuilder builder = {};
  ASSERT_NE(
      builder.AddUniform({"scalar", SLType::Float, Precision::Default, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  auto data = UniformData::Make(builder.IR().interface, ShaderStage::Fragment);
  ASSERT_NE(data, nullptr);
  EXPECT_FALSE(data->hasUploadError());
  const float value = 1.0f;
  data->setData("scalar", value);
  EXPECT_TRUE(data->hasUploadError());
}

TEST(UniformDataTest, ResolvesTheMemberByOwner) {
  InterfaceIR interface = {};
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 0, 32, "FragmentUniformBlock"});
  // Two processors declare the same base name; only the owner tells their slots apart.
  interface.uniforms.push_back({"kernel_P0", SLType::Float4, Precision::High, ShaderStage::Fragment,
                                1, 0, 0, 16, 16, "kernel", 0});
  interface.uniforms.push_back({"kernel_P1", SLType::Float4, Precision::High, ShaderStage::Fragment,
                                1, 0, 16, 16, 16, "kernel", 1});
  auto data = UniformData::Make(interface, ShaderStage::Fragment);
  ASSERT_NE(data, nullptr);
  EXPECT_EQ(data->size(), 32u);

  std::vector<uint8_t> buffer(data->size(), 0);
  data->setBuffer(buffer.data());
  const std::array<float, 4> first = {1.0f, 1.0f, 1.0f, 1.0f};
  const std::array<float, 4> second = {2.0f, 2.0f, 2.0f, 2.0f};
  data->setOwner(0);
  data->setData("kernel", first);
  data->setOwner(1);
  data->setData("kernel", second);
  EXPECT_FALSE(data->hasUploadError());
  EXPECT_EQ(std::memcmp(buffer.data() + 0, first.data(), sizeof(float) * 4), 0);
  EXPECT_EQ(std::memcmp(buffer.data() + 16, second.data(), sizeof(float) * 4), 0);
}

TEST(UniformDataTest, ResolvesManySameNamedMembersWithSparseOwners) {
  constexpr uint32_t count = 256;
  InterfaceIR interface = {};
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 0, count * 4, "FragmentUniformBlock"});
  for (uint32_t i = 0; i < count; ++i) {
    interface.uniforms.push_back({"gain_" + std::to_string(i), SLType::Float, Precision::High,
                                  ShaderStage::Fragment, 1, 0, i * 4, 4, 0, "gain",
                                  (count - i) * 2});
  }
  auto data = UniformData::Make(interface, ShaderStage::Fragment);
  ASSERT_NE(data, nullptr);
  std::array<float, count> buffer = {};
  data->setBuffer(buffer.data());
  for (uint32_t i = 1; i <= count; ++i) {
    data->setOwner(i * 2);
    data->setData("gain", static_cast<float>(i));
    EXPECT_EQ(buffer[count - i], static_cast<float>(i));
  }
  EXPECT_FALSE(data->hasUploadError());
  EXPECT_FALSE(data->hasUnwrittenMembers());
  data->setBuffer(buffer.data());
  data->setOwner(3);
  data->setData("gain", 1.0f);
  EXPECT_TRUE(data->hasUploadError());
  EXPECT_EQ(data->unwrittenMembers().size(), count);
}

TEST(UniformDataTest, RejectsAnUnknownOwnerAndAnOversizedWrite) {
  InterfaceIR interface = {};
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 0, 16, "FragmentUniformBlock"});
  interface.uniforms.push_back({"scalar", SLType::Float, Precision::High, ShaderStage::Fragment, 1,
                                0, 0, 4, 4, "scalar", 3});
  auto data = UniformData::Make(interface, ShaderStage::Fragment);
  ASSERT_NE(data, nullptr);
  std::vector<uint8_t> buffer(data->size(), 0);
  data->setBuffer(buffer.data());

  const float value = 1.0f;
  data->setOwner(1);  // No member is owned by processor 1.
  data->setData("scalar", value);
  EXPECT_TRUE(data->hasUploadError());

  // A fresh buffer clears the recorded failure, so the oversized write below is checked on its own.
  data->setBuffer(buffer.data());
  EXPECT_FALSE(data->hasUploadError());
  data->setOwner(3);
  const std::array<float, 2> tooLarge = {1.0f, 2.0f};
  data->setData("scalar", tooLarge);
  EXPECT_TRUE(data->hasUploadError());
}

TEST(UniformDataTest, CountsTheMembersNoWriteReached) {
  InterfaceIR interface = {};
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 0, 32, "FragmentUniformBlock"});
  interface.uniforms.push_back({"scalar", SLType::Float, Precision::High, ShaderStage::Fragment, 1,
                                0, 0, 4, 4, "scalar", 0});
  interface.uniforms.push_back({"vector4", SLType::Float4, Precision::High, ShaderStage::Fragment,
                                1, 0, 16, 16, 16, "vector4", 0});
  auto data = UniformData::Make(interface, ShaderStage::Fragment);
  ASSERT_NE(data, nullptr);
  std::vector<uint8_t> buffer(data->size(), 0);
  data->setBuffer(buffer.data());
  EXPECT_EQ(data->unwrittenMembers().size(), 2u);

  data->setOwner(0);
  const float value = 1.0f;
  data->setData("scalar", value);
  data->setData("scalar", value);
  EXPECT_TRUE(data->hasUnwrittenMembers());
  EXPECT_EQ(data->unwrittenMembers().size(), 1u);

  const std::array<float, 4> vector4 = {1.0f, 2.0f, 3.0f, 4.0f};
  data->setData("vector4", vector4);
  EXPECT_FALSE(data->hasUnwrittenMembers());
  EXPECT_EQ(data->unwrittenMembers().size(), 0u);
  data->setBuffer(buffer.data());
  EXPECT_TRUE(data->hasUnwrittenMembers());
  EXPECT_EQ(data->unwrittenMembers().size(), 2u);
}

TEST(UniformDataTest, RefusesTwoBlocksInOneStage) {
  InterfaceIR interface = {};
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 0, 16, "FragmentUniformBlock"});
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 1, 16, "FragmentExtraBlock"});
  EXPECT_EQ(UniformData::Make(interface, ShaderStage::Fragment), nullptr);
}

}  // namespace tgfx
