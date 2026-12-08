/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/printers/ExprPrinter.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

// The call and sample creators anchor their result: the value is a local whose one statement reads
// the expression, so printing that statement's source is what checks the argument spelling.
bool AppendAnchoredExpression(const ProgramIRBuilder& builder, ValueID anchored, std::string* out,
                              std::string* error) {
  for (const auto& statement : builder.IR().fragmentStatements) {
    if (statement.kind == IRStatementKind::Assign && statement.dst.base == anchored) {
      return ExprPrinter::Append(builder.IR(), ValueNames{}, StagedExprs{},
                                 ShaderLibraryLanguage::GLSL, statement.src, out, error);
    }
  }
  *error = "the value carries no anchoring statement";
  return false;
}

}  // namespace

TEST(ExprPrinterTest, EmitsLumaCall) {
  ProgramIRBuilder builder = {};
  const auto input =
      builder.InternValue("inputColor", SLType::Float4, Precision::High, IRValueKind::Local);
  const auto kr = builder.InternValue("kr", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto kg = builder.InternValue("kg", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto kb = builder.InternValue("kb", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto result = builder.CreateCall(OperatorID::Luma, {input, kr, kg, kb});

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, result, &expression, &error)) << error;
  EXPECT_EQ(expression, "pmApplyLuma(inputColor, kr, kg, kb)");
}

TEST(ExprPrinterTest, FormatsFloatConstants) {
  ProgramIRBuilder builder = {};
  const auto input =
      builder.InternValue("inputColor", SLType::Float4, Precision::High, IRValueKind::Local);
  const auto zero = builder.CreateConstant(0.0f);
  const auto result = builder.CreateCall(OperatorID::AlphaThreshold, {input, zero});

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, result, &expression, &error)) << error;
  EXPECT_EQ(expression, "pmApplyAlphaThreshold(inputColor, 0.0)");
}

TEST(ExprPrinterTest, EmitsTheKernelSlotsAsNamedArguments) {
  ProgramIRBuilder builder = {};
  std::vector<ValueID> kernelSlotValues = {};
  for (int slot = 0; slot < 17; ++slot) {
    kernelSlotValues.push_back(builder.InternValue("kernelSlot" + std::to_string(slot),
                                                   SLType::Float4, Precision::High,
                                                   IRValueKind::Uniform));
  }
  const auto offset = builder.CreateConstant(2.0f);
  kernelSlotValues.push_back(offset);
  const auto result = builder.CreateCall(OperatorID::KernelWeight, kernelSlotValues);

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, result, &expression, &error)) << error;
  EXPECT_EQ(
      expression,
      "tgfxKernelWeight(kernelSlot0, kernelSlot1, kernelSlot2, kernelSlot3, kernelSlot4, "
      "kernelSlot5, kernelSlot6, kernelSlot7, kernelSlot8, kernelSlot9, kernelSlot10, "
      "kernelSlot11, kernelSlot12, kernelSlot13, kernelSlot14, kernelSlot15, kernelSlot16, 2.0)");
}

TEST(ExprPrinterTest, RejectsAnInvalidValue) {
  ProgramIRBuilder builder = {};
  std::string expression = {};
  std::string error = {};
  EXPECT_FALSE(ExprPrinter::Append(builder.IR(), ValueNames{}, StagedExprs{},
                                   ShaderLibraryLanguage::GLSL, INVALID_VALUE_ID, &expression,
                                   &error));
  EXPECT_FALSE(error.empty());
}

}  // namespace tgfx
