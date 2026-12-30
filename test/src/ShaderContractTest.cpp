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
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

// The uniform upload contract at the unit level: a declared member a processor's onSetData never
// writes must surface with the owner and base name that name the responsible processor, and a
// write under the wrong owner fails the upload instead of landing in another processor's slot.
// ProgramInfo::validateUniformUpload turns these lists into a hard program-build failure, so a
// leak here means silent zeroed uniforms on the GPU.

#include <array>
#include <vector>
#include "gpu/UniformData.h"
#include "gpu/ir/ProgramIR.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

class ShaderContractTest : public testing::Test {
 protected:
  void SetUp() override {
    interface = {};
    UniformBlockIR block = {};
    block.stage = ShaderStage::Fragment;
    block.size = 32;
    interface.uniformBlocks.push_back(block);

    AddUniform("kr_P1", "kr", 1, 0, 4);
    AddUniform("kg_P1", "kg", 1, 4, 4);
    AddUniform("kb_P1", "kb", 1, 8, 4);
    AddUniform("subset_P5", "subset", 5, 16, 16);

    data = UniformData::Make(interface, ShaderStage::Fragment);
    ASSERT_NE(data, nullptr);
    data->setBuffer(scratch.data());
  }

  // One declared uniform with the mangled name, the upload base name, the owning processor index
  // and the std140 window inside the block.
  void AddUniform(const std::string& name, const std::string& baseName, uint32_t owner,
                  uint32_t offset, uint32_t size) {
    UniformIR uniform = {};
    uniform.name = name;
    uniform.baseName = baseName;
    uniform.owner = owner;
    uniform.stage = ShaderStage::Fragment;
    uniform.offset = offset;
    uniform.size = size;
    interface.uniforms.push_back(uniform);
  }

  InterfaceIR interface = {};
  std::unique_ptr<UniformData> data = {};
  std::array<uint8_t, 32> scratch = {};
};

TEST_F(ShaderContractTest, UnwrittenMembersReportOwnerAndBaseName) {
  data->setOwner(1);
  data->setData("kr", 0.2126f);

  const auto members = data->unwrittenMembers();
  ASSERT_EQ(members.size(), 3u);
  EXPECT_EQ(members[0].owner, 1u);
  EXPECT_EQ(members[0].baseName, "kb");
  EXPECT_EQ(members[1].owner, 1u);
  EXPECT_EQ(members[1].baseName, "kg");
  EXPECT_EQ(members[2].owner, 5u);
  EXPECT_EQ(members[2].baseName, "subset");
}

TEST_F(ShaderContractTest, WritingEveryMemberClearsTheReport) {
  data->setOwner(1);
  const float scalars[3] = {0.2126f, 0.7152f, 0.0722f};
  data->setData("kr", scalars[0]);
  data->setData("kg", scalars[1]);
  data->setData("kb", scalars[2]);
  data->setOwner(5);
  std::array<float, 4> subset = {0.0f, 0.0f, 1.0f, 1.0f};
  data->setData("subset", subset);

  EXPECT_TRUE(data->unwrittenMembers().empty());
  EXPECT_FALSE(data->hasUploadError());
}

TEST_F(ShaderContractTest, StartingAnUploadClearsThePreviousFailure) {
  data->setOwner(2);
  data->setData("kr", 1.0f);
  ASSERT_TRUE(data->hasUploadError());
#if DEBUG
  ASSERT_FALSE(data->uploadErrorDetail().empty());
#endif
  ASSERT_TRUE(data->hasUnwrittenMembers());

  // The next upload starts from a clean slate: the previous failure and write marks describe that
  // upload only, so a draw is not skipped because an earlier one failed.
  data->setBuffer(scratch.data());
  EXPECT_FALSE(data->hasUploadError());
#if DEBUG
  EXPECT_TRUE(data->uploadErrorDetail().empty());
#endif
  EXPECT_TRUE(data->hasUnwrittenMembers());

  data->setOwner(1);
  data->setData("kr", 0.2126f);
  EXPECT_FALSE(data->hasUploadError());
  EXPECT_TRUE(data->hasUnwrittenMembers());
}

TEST_F(ShaderContractTest, WritingEveryMemberClearsTheUnwrittenFlag) {
  data->setOwner(1);
  const float scalars[3] = {0.2126f, 0.7152f, 0.0722f};
  data->setData("kr", scalars[0]);
  data->setData("kg", scalars[1]);
  data->setData("kb", scalars[2]);
  EXPECT_TRUE(data->hasUnwrittenMembers());
  data->setOwner(5);
  std::array<float, 4> subset = {0.0f, 0.0f, 1.0f, 1.0f};
  data->setData("subset", subset);
  EXPECT_FALSE(data->hasUnwrittenMembers());
}

TEST_F(ShaderContractTest, RejectsAShortWrite) {
  // A write shorter than its member would leave the untouched bytes holding the previous draw's
  // values, so the size must match exactly rather than merely not exceed the member.
  data->setOwner(5);
  std::array<float, 2> half = {0.0f, 1.0f};
  data->setData("subset", half);

  EXPECT_TRUE(data->hasUploadError());
#if DEBUG
  EXPECT_NE(data->uploadErrorDetail().find("wrote 8 bytes into 16"), std::string::npos);
#endif
}

TEST_F(ShaderContractTest, WritingUnderTheWrongOwnerFailsAndStaysUnwritten) {
  // Owner 2 declares nothing: the write must fail the upload, not fall into owner 1's slot.
  data->setOwner(2);
  data->setData("kr", 1.0f);

  EXPECT_TRUE(data->hasUploadError());
  const auto members = data->unwrittenMembers();
  ASSERT_EQ(members.size(), 4u);
  for (const auto& member : members) {
    if (member.owner == 1u) {
      EXPECT_EQ(member.baseName == "kr" || member.baseName == "kg" || member.baseName == "kb",
                true);
    } else {
      EXPECT_EQ(member.owner, 5u);
      EXPECT_EQ(member.baseName, "subset");
    }
  }
}

}  // namespace
}  // namespace tgfx
