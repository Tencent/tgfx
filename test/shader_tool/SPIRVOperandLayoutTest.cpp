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

#include <fstream>
#include <regex>
#include <string>
#include <vector>
#include "compile/SpirvExport.h"
#include "compile/SpirvInstructions.h"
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

TEST(SPIRVOperandLayoutTest, RejectsMissingAndUnterminatedStrings) {
  std::vector<uint32_t> positions;
  std::string error;
  const uint32_t invalid[] = {0x41414141u};
  EXPECT_FALSE(FindSpirvIdOperands(10, invalid, 0, &positions, &error));
  EXPECT_FALSE(FindSpirvIdOperands(10, invalid, 1, &positions, &error));
}

TEST(SPIRVOperandLayoutTest, ChecksOperandsBeforeExport) {
  for (const auto& operands : {std::vector<uint32_t>{1, 2, 3, 1}, std::vector<uint32_t>{1, 2}}) {
    auto words = MakeModule();
    AppendInstruction(&words, 54, {1, 2, 0, 3});
    AppendInstruction(&words, 61, operands);
    AppendInstruction(&words, 56, {});
    std::string error;
    EXPECT_FALSE(CheckLinkableModule(words, &error));
  }
}

TEST(SPIRVOperandLayoutTest, CollectsIdsAcrossStringsAndRepeatedPairs) {
  std::vector<uint32_t> positions;
  std::string error;
  const uint32_t entry[] = {4, 1, 0x6E69616Du, 0, 6, 7};  // OpEntryPoint Fragment %1 "main" %6 %7
  ASSERT_TRUE(FindSpirvIdOperands(15, entry, 6, &positions, &error)) << error;
  EXPECT_EQ(positions, (std::vector<uint32_t>{1, 4, 5}));
  const uint32_t cases[] = {1, 2, 3, 4, 5, 6};  // OpSwitch %1 %2 3 %4 5 %6
  ASSERT_TRUE(FindSpirvIdOperands(251, cases, 6, &positions, &error)) << error;
  EXPECT_EQ(positions, (std::vector<uint32_t>{0, 1, 3, 5}));
  EXPECT_FALSE(FindSpirvIdOperands(251, cases, 5, &positions, &error));
}

TEST(SPIRVOperandLayoutTest, EnforcesOptionalOperandsAndEnumerantArity) {
  std::vector<uint32_t> positions;
  std::string error;
  const uint32_t load[] = {1, 2, 3, 1};  // OpLoad with an unsupported memory mask
  EXPECT_TRUE(FindSpirvIdOperands(61, load, 3, &positions, &error)) << error;
  EXPECT_FALSE(FindSpirvIdOperands(61, load, 4, &positions, &error));
  const uint32_t mode[] = {1, 7, 9};  // OriginUpperLeft takes no parameters.
  EXPECT_TRUE(FindSpirvIdOperands(16, mode, 2, &positions, &error)) << error;
  EXPECT_FALSE(FindSpirvIdOperands(16, mode, 3, &positions, &error));
}

TEST(SPIRVOperandLayoutTest, AcceptsTheOpcodesAFrameAndAnOperatorEmit) {
  auto words = MakeModule();
  AppendInstruction(&words, 17, {1});                  // OpCapability Shader
  AppendInstruction(&words, 14, {0, 1});               // OpMemoryModel
  AppendInstruction(&words, 46, {1, 12});              // OpConstantNull
  AppendInstruction(&words, 43, {1, 2, 0x3F800000u});  // OpConstant
  AppendInstruction(&words, 12, {1, 3, 4, 46, 5, 6});  // OpExtInst
  AppendInstruction(&words, 245, {1, 7, 8, 9});        // OpPhi: one (value, parent) pair
  AppendInstruction(&words, 54, {1, 10, 0, 11});       // OpFunction
  AppendInstruction(&words, 56, {});                   // OpFunctionEnd
  std::string error = {};
  EXPECT_TRUE(CheckLinkableModule(words, &error)) << error;
}

TEST(SPIRVOperandLayoutTest, RejectsAModuleThatCarriesNoFunction) {
  auto words = MakeModule();
  AppendInstruction(&words, 17, {1});  // OpCapability Shader
  std::string error = {};
  EXPECT_FALSE(CheckLinkableModule(words, &error));
  EXPECT_NE(error.find("0 functions"), std::string::npos) << error;
}

TEST(SPIRVOperandLayoutTest, RejectsAModuleThatCarriesTwoFunctions) {
  auto words = MakeModule();
  AppendInstruction(&words, 54, {1, 2, 0, 3});  // OpFunction
  AppendInstruction(&words, 56, {});            // OpFunctionEnd
  AppendInstruction(&words, 54, {1, 4, 0, 3});  // OpFunction
  AppendInstruction(&words, 56, {});            // OpFunctionEnd
  std::string error = {};
  EXPECT_FALSE(CheckLinkableModule(words, &error));
  EXPECT_NE(error.find("2 functions"), std::string::npos) << error;
}

TEST(SPIRVOperandLayoutTest, RejectsAModuleThatCarriesAnEntryPoint) {
  auto words = MakeModule();
  AppendInstruction(&words, 15, {4, 1, 0x6E69616Du, 0x00000000u});  // OpEntryPoint Fragment "main"
  AppendInstruction(&words, 54, {1, 2, 0, 3});                      // OpFunction
  AppendInstruction(&words, 56, {});                                // OpFunctionEnd
  std::string error = {};
  EXPECT_FALSE(CheckLinkableModule(words, &error));
  EXPECT_NE(error.find("entry point"), std::string::npos) << error;
}

TEST(SPIRVOperandLayoutTest, AcceptsEveryOpcodeTheFrameEmittersMayProduce) {
  // The generated table's accepted opcodes are hand-maintained; a new opcode in the writer's enum
  // that nobody added there would only fail when a draw links it.
  std::ifstream header(std::string(TGFX_SOURCE_DIR) + "/src/gpu/spirv/SPIRVWriter.h");
  ASSERT_TRUE(header.is_open());
  const std::regex opcode(R"(^\s+OP\w+ = (\d+),)");
  std::string line = {};
  size_t checked = 0;
  while (std::getline(header, line)) {
    std::smatch match = {};
    if (!std::regex_search(line, match, opcode)) {
      continue;
    }
    const auto value = static_cast<uint32_t>(std::stoul(match[1].str()));
    EXPECT_TRUE(spirv::IsSupportedOpcode(value)) << "opcode " << value << " is not accepted";
    ++checked;
  }
  EXPECT_GT(checked, 60u);
}

TEST(SPIRVOperandLayoutTest, RejectsAnOpcodeTheLinkerDoesNotAccept) {
  auto words = MakeModule();
  AppendInstruction(&words, 29, {1, 2});  // OpTypeRuntimeArray: in the grammar, not accepted
  std::string error = {};
  EXPECT_FALSE(CheckLinkableModule(words, &error));
  EXPECT_NE(error.find("opcode 29"), std::string::npos) << error;
}

TEST(SPIRVOperandLayoutTest, RejectsExplicitLodUntilImageOperandsCanBeRemapped) {
  auto words = MakeModule();
  AppendInstruction(&words, 88, {1, 2, 3, 4, 2, 5});  // OpImageSampleExplicitLod with Lod
  std::string error;
  EXPECT_FALSE(CheckLinkableModule(words, &error));
  EXPECT_NE(error.find("opcode 88"), std::string::npos) << error;

  const uint32_t operands[] = {1, 2, 3, 4, 2, 5};
  std::vector<uint32_t> positions;
  error.clear();
  EXPECT_FALSE(FindSpirvIdOperands(88, operands, 6, &positions, &error));
  EXPECT_NE(error.find("opcode 88: explicit Lod"), std::string::npos) << error;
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
