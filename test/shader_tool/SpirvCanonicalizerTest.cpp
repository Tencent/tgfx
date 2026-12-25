/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <cstdint>
#include <string>
#include <vector>
#include "compile/SpirvCanonicalizer.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

constexpr uint16_t kOpFunction = 54;
constexpr uint16_t kOpFunctionParameter = 55;
constexpr uint16_t kOpFunctionEnd = 56;
constexpr uint16_t kOpLoad = 61;
constexpr uint16_t kOpStore = 62;
constexpr uint16_t kOpAccessChain = 65;
constexpr uint16_t kOpPtrAccessChain = 67;
constexpr uint16_t kOpInBoundsPtrAccessChain = 70;
constexpr uint16_t kOpReturn = 253;
constexpr uint16_t kOpLabel = 248;

void AppendInstruction(std::vector<uint32_t>* words, uint16_t opcode,
                       const std::vector<uint32_t>& operands) {
  words->push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | opcode);
  words->insert(words->end(), operands.begin(), operands.end());
}

// One function with a single parameter: OpFunction, OpFunctionParameter, the entry label, then
// whatever body the test asks for, then OpReturn and OpFunctionEnd.
std::vector<uint32_t> FunctionWithParameter(
    const std::vector<std::pair<uint16_t, std::vector<uint32_t>>>& body) {
  std::vector<uint32_t> words = {0x07230203u, 0x00010000u, 0u, 0u, 0u};
  AppendInstruction(&words, kOpFunction, {1, 10, 0, 11});    // OpFunction
  AppendInstruction(&words, kOpFunctionParameter, {2, 12});  // parameter %12
  AppendInstruction(&words, kOpLabel, {20});                 // entry block
  for (const auto& instruction : body) {
    AppendInstruction(&words, instruction.first, instruction.second);
  }
  AppendInstruction(&words, kOpReturn, {});       // OpReturn
  AppendInstruction(&words, kOpFunctionEnd, {});  // OpFunctionEnd
  return words;
}

}  // namespace

TEST(SpirvCanonicalizerTest, AcceptsAModuleThatOnlyReadsItsParameter) {
  auto words = FunctionWithParameter({{kOpLoad, {2, 13, 12}}});  // %13 = load %12
  std::string error = {};
  EXPECT_TRUE(CheckCatalogModule(words, &error)) << error;
}

TEST(SpirvCanonicalizerTest, RejectsAStoreToAParameter) {
  auto words = FunctionWithParameter({{kOpStore, {12, 13}}});  // store %13 -> %12
  std::string error = {};
  EXPECT_FALSE(CheckCatalogModule(words, &error));
  EXPECT_NE(error.find("writes to its own parameter"), std::string::npos) << error;
}

TEST(SpirvCanonicalizerTest, RejectsAStoreThroughAnAccessChainOfAParameter) {
  // Component writes (`yuv.x = ...`) arrive as an access chain into the parameter followed by a
  // store through the chain, never as a store to the parameter itself.
  auto words = FunctionWithParameter({{kOpAccessChain, {2, 14, 12, 15}},  // %14 = access %12[%15]
                                      {kOpStore, {14, 13}}});             // store %13 -> %14
  std::string error = {};
  EXPECT_FALSE(CheckCatalogModule(words, &error));
  EXPECT_NE(error.find("writes to its own parameter"), std::string::npos) << error;
}

TEST(SpirvCanonicalizerTest, RejectsAModuleWhoseInstructionsDoNotParse) {
  std::vector<uint32_t> words = {0x07230203u, 0x00010000u, 0u, 0u, 0u, 0xFFFF0001u};
  std::string error = {};
  EXPECT_FALSE(CheckCatalogModule(words, &error));
  EXPECT_NE(error.find("do not parse"), std::string::npos) << error;
}

// A pointer variant carries an Element right after the Base, so the source pointer is still the
// Base: reading the Element instead would let a write through the derived pointer pass unnoticed.
TEST(SpirvCanonicalizerTest, RejectsAStoreThroughAPtrAccessChainOfAParameter) {
  for (const auto opcode : {kOpPtrAccessChain, kOpInBoundsPtrAccessChain}) {
    auto words = FunctionWithParameter({{opcode, {2, 14, 12, 15}},  // %14 = ptr-access %12[%15]
                                        {kOpStore, {14, 13}}});     // store %13 -> %14
    std::string error = {};
    EXPECT_FALSE(CheckCatalogModule(words, &error)) << opcode;
    EXPECT_NE(error.find("writes to its own parameter"), std::string::npos) << error;
  }
}

}  // namespace tgfx
