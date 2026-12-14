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

#include <string>
#include <vector>
#include "compile/SPIRVLibrary.h"
#include "gpu/spirv/SPIRVOperandLayout.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

void AppendInstruction(std::vector<uint32_t>* words, uint16_t opcode,
                       const std::vector<uint32_t>& operands) {
  words->push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | opcode);
  words->insert(words->end(), operands.begin(), operands.end());
}

std::vector<uint32_t> MakeModule() {
  return {0x07230203u, 0x00010000u, 0u, 0u, 0u};
}

}  // namespace

TEST(SPIRVOperandLayoutTest, AcceptsTheOpcodesAFrameAndAnOperatorEmit) {
  auto words = MakeModule();
  AppendInstruction(&words, 17, {1});                  // OpCapability Shader
  AppendInstruction(&words, 14, {0, 1});               // OpMemoryModel
  AppendInstruction(&words, 43, {1, 2, 0x3F800000u});  // OpConstant
  AppendInstruction(&words, 12, {1, 3, 4, 46, 5, 6});  // OpExtInst
  AppendInstruction(&words, 245, {1, 7, 8, 9});        // OpPhi: one (value, parent) pair
  std::string error = {};
  EXPECT_TRUE(CheckLinkableModule(words, &error)) << error;
}

TEST(SPIRVOperandLayoutTest, RejectsAnOpcodeTheLinkerDoesNotAccept) {
  auto words = MakeModule();
  AppendInstruction(&words, 29, {1, 2});  // OpTypeRuntimeArray: in the grammar, not accepted
  std::string error = {};
  EXPECT_FALSE(CheckLinkableModule(words, &error));
  EXPECT_NE(error.find("opcode 29"), std::string::npos) << error;
}

TEST(SPIRVOperandLayoutTest, RejectsATruncatedInstruction) {
  auto words = MakeModule();
  words.push_back((4u << 16) | 43);  // claims four words and carries none
  std::string error = {};
  EXPECT_FALSE(CheckLinkableModule(words, &error));
  EXPECT_NE(error.find("do not parse"), std::string::npos) << error;
}

TEST(SPIRVOperandLayoutTest, DescribesTheOperandsALinkerRemaps) {
  const auto* extInst = spirv::FindOperandLayout(12);
  ASSERT_TRUE(extInst != nullptr);
  ASSERT_EQ(extInst->count, 5u);
  EXPECT_EQ(spirv::KindOf(extInst->operands[0]), spirv::OperandKind::ResultType);
  EXPECT_EQ(spirv::KindOf(extInst->operands[1]), spirv::OperandKind::Result);
  EXPECT_EQ(spirv::KindOf(extInst->operands[2]), spirv::OperandKind::Ref);
  EXPECT_EQ(spirv::KindOf(extInst->operands[3]), spirv::OperandKind::Literal);
  EXPECT_EQ(spirv::QuantifierOf(extInst->operands[4]), spirv::OperandQuantifier::Repeat);
  const auto* linkage = spirv::FindDecorationLayout(41);
  ASSERT_TRUE(linkage != nullptr);
  EXPECT_EQ(spirv::KindOf(linkage->operands[0]), spirv::OperandKind::String);
}

}  // namespace tgfx
