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

#include <vector>
#include "compile/SpirvExport.h"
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

TEST(OperatorABITest, ChecksTheReturnTypeBeforeTheParameters) {
  auto words = MakeModule();
  AppendInstruction(&words, 71, {1, 41, 0x66u, 0});  // Export f.
  AppendInstruction(&words, 22, {2, 32});            // float
  AppendInstruction(&words, 21, {3, 32, 1});         // int
  AppendInstruction(&words, 32, {4, 7, 3});          // pointer to int
  AppendInstruction(&words, 33, {5, 2, 4});          // float f(int)
  AppendInstruction(&words, 54, {2, 1, 0, 5});
  std::string error;
  auto reflected = ReflectFunctionSignature(words, "f", &error);
  ASSERT_TRUE(error.empty()) << error;
  EXPECT_TRUE(MatchesDeclaredAbi({SLType::Float, SLType::Int}, reflected));
  EXPECT_FALSE(MatchesDeclaredAbi({SLType::Int, SLType::Int}, reflected));
}

TEST(OperatorABITest, RejectsATypeInstructionWithoutItsRequiredOperands) {
  auto words = MakeModule();
  AppendInstruction(&words, 32, {1, 7});  // OpTypePointer without its pointee type.
  std::string error = {};
  EXPECT_TRUE(ReflectFunctionSignature(words, "missing", &error).empty());
  EXPECT_NE(error.find("type instruction is truncated"), std::string::npos) << error;
}

TEST(OperatorABITest, RejectsALinkageNameThatEscapesItsInstruction) {
  auto words = MakeModule();
  AppendInstruction(&words, 71, {1, 41, 0x41414141u});  // OpDecorate with no NUL in the name.
  std::string error = {};
  EXPECT_TRUE(ReflectFunctionSignature(words, "missing", &error).empty());
  EXPECT_NE(error.find("no NUL-terminated name"), std::string::npos) << error;
}

TEST(OperatorABITest, MapsTheDeclarationVocabulary) {
  EXPECT_EQ(AbiOf(SLType::Float), OperatorABIType::Float);
  EXPECT_EQ(AbiOf(SLType::Int), OperatorABIType::Int);
  EXPECT_EQ(AbiOf(SLType::Float2), OperatorABIType::Vec2);
  EXPECT_EQ(AbiOf(SLType::Float3), OperatorABIType::Vec3);
  EXPECT_EQ(AbiOf(SLType::Float4), OperatorABIType::Vec4);
  EXPECT_EQ(AbiOf(SLType::Float3x3), OperatorABIType::Mat3);
  EXPECT_EQ(AbiOf(SLType::Float4x4), OperatorABIType::Mat4);
  EXPECT_EQ(AbiOf(SLType::Int2), OperatorABIType::IVec2);
  EXPECT_EQ(AbiOf(SLType::Int3), OperatorABIType::IVec3);
  EXPECT_EQ(AbiOf(SLType::Int4), OperatorABIType::IVec4);
  EXPECT_EQ(AbiOf(SLType::Float2x2), OperatorABIType::Mat2);
  EXPECT_EQ(AbiOf(SLType::Texture2DSampler), OperatorABIType::SampledImage);
  EXPECT_EQ(AbiOf(SLType::Texture2DRectSampler), OperatorABIType::SampledImage);
  EXPECT_EQ(AbiOf(SLType::TextureExternalSampler), OperatorABIType::SampledImage);
}

TEST(OperatorABITest, RejectsTypesWithoutAnAbiSpelling) {
  // Half has no row in the GLSL type table, so it never reaches a module.
  EXPECT_EQ(AbiOf(SLType::Half), OperatorABIType::Unknown);
}

TEST(OperatorABITest, MatchesOnlyWhenEveryParameterAgrees) {
  const std::vector<SLType> declared = {SLType::Float4, SLType::Float, SLType::Float,
                                        SLType::Float};
  EXPECT_TRUE(MatchesDeclaredAbi(declared, {OperatorABIType::Vec4, OperatorABIType::Float,
                                            OperatorABIType::Float, OperatorABIType::Float}));
  // A shorter or longer module signature is a mismatch even when the common prefix agrees.
  EXPECT_FALSE(MatchesDeclaredAbi(
      declared, {OperatorABIType::Vec4, OperatorABIType::Float, OperatorABIType::Float}));
  // The failure the wrapper compile cannot see: a parameter lowered to another scalar type.
  EXPECT_FALSE(MatchesDeclaredAbi(declared, {OperatorABIType::Vec4, OperatorABIType::Float,
                                             OperatorABIType::Int, OperatorABIType::Float}));
  EXPECT_FALSE(MatchesDeclaredAbi({}, {OperatorABIType::Float}));
  EXPECT_TRUE(MatchesDeclaredAbi({}, {}));
}

TEST(OperatorABITest, DescribesBothSidesForDiagnostics) {
  const std::vector<SLType> declared = {SLType::Float4, SLType::Texture2DSampler};
  EXPECT_EQ(DescribeAbi(declared), "vec4, sampler");
  EXPECT_EQ(DescribeAbi(
                std::vector<OperatorABIType>{OperatorABIType::Vec4, OperatorABIType::SampledImage}),
            "vec4, sampler");
}

}  // namespace tgfx
