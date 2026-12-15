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
// The dialect of the language under test. The expression printer reads the language for the shared
// name tables and asks the dialect for a texture read; no other member reaches an expression, so a
// dialect that carries the language alone is enough and the test never links a backend printer.
TextDialect TestDialect(ShaderLibraryLanguage language) {
  TextDialect dialect = {};
  dialect.language = language;
  return dialect;
}

// the expression, so printing that statement's source is what checks the argument spelling.
bool AppendAnchoredExpression(
    const ProgramIRBuilder& builder, ValueID anchored, std::string* out, std::string* error,
    const TextDialect& dialect = TestDialect(ShaderLibraryLanguage::GLSL)) {
  for (const auto& statement : builder.IR().fragmentStatements) {
    if (statement.kind == IRStatementKind::Assign && statement.dst.base == anchored) {
      return ExprPrinter::Append(builder.IR(), ValueNames{}, StagedExprs{}, dialect, statement.src,
                                 out, error);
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
  EXPECT_EQ(expression, "tgfxApplyLuma(inputColor, kr, kg, kb)");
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
  EXPECT_EQ(expression, "tgfxApplyAlphaThreshold(inputColor, 0.0)");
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
  // The slot count follows the offset: the weight function guards its slot branches with it.
  kernelSlotValues.push_back(builder.CreateIntConstant(6));
  const auto result = builder.CreateCall(OperatorID::KernelWeight, kernelSlotValues);

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, result, &expression, &error)) << error;
  EXPECT_EQ(expression,
            "tgfxKernelWeight(kernelSlot0, kernelSlot1, kernelSlot2, kernelSlot3, kernelSlot4, "
            "kernelSlot5, kernelSlot6, kernelSlot7, kernelSlot8, kernelSlot9, kernelSlot10, "
            "kernelSlot11, kernelSlot12, kernelSlot13, kernelSlot14, kernelSlot15, kernelSlot16, "
            "2.0, 6)");
}

TEST(ExprPrinterTest, PrintsAMatrixConstructInIrOrderForEveryLanguage) {
  ProgramIRBuilder builder = {};
  std::vector<ValueID> arguments = {};
  for (int index = 1; index <= 9; ++index) {
    arguments.push_back(builder.CreateConstant(static_cast<float>(index)));
  }
  const auto matrix = builder.CreateConstruct(SLType::Float3x3, arguments);
  ASSERT_NE(matrix, INVALID_VALUE_ID);
  const auto target =
      builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local, "matrix");
  ASSERT_NE(target, INVALID_VALUE_ID);
  builder.Assign({target}, matrix);
  ASSERT_FALSE(builder.Failed());

  std::string glsl = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, target, &glsl, &error)) << error;
  // GLSL fills a matrix column by column, so the arguments keep their order.
  EXPECT_NE(glsl.find("mat3(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0)"), std::string::npos);

  std::string hlsl = {};
  error.clear();
  ASSERT_TRUE(AppendAnchoredExpression(builder, target, &hlsl, &error,
                                       TestDialect(ShaderLibraryLanguage::HLSL)))
      << error;
  // HLSL fills it row by row, so the same order builds the transpose that mul(vector, matrix)
  // consumes. A second transpose here would produce G^T * v for every non-symmetric matrix.
  EXPECT_NE(hlsl.find("float3x3(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0)"), std::string::npos);
}

// Repeated scalar operands are a component-wise matrix construct, never the one-operand scalar
// broadcast: GLSL would read that spelling as a diagonal matrix while SPIR-V builds every
// component from the scalar.
TEST(ExprPrinterTest, PrintsEveryScalarOperandOfAMatrixConstruct) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto matrix =
      builder.CreateConstruct(SLType::Float3x3, {one, one, one, one, one, one, one, one, one});
  ASSERT_NE(matrix, INVALID_VALUE_ID);
  const auto target =
      builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local, "matrix");
  builder.Assign({target}, matrix);
  ASSERT_FALSE(builder.Failed());

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, target, &expression, &error)) << error;
  EXPECT_EQ(expression, "mat3(1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0)");
}

// HLSL spells only a matrix product with two non-scalar operands as mul(); a scalar factor keeps
// the ordinary multiplication operator.
TEST(ExprPrinterTest, KeepsScalarMatrixProductsAsMultiplicationInHlsl) {
  ProgramIRBuilder builder = {};
  const auto matrix =
      builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local, "matrix");
  const auto scale = builder.CreateConstant(2.0f);
  const auto product = builder.CreateBinary(IRBinaryOp::Mul, matrix, scale);
  ASSERT_NE(product, INVALID_VALUE_ID);
  const auto target =
      builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local, "product");
  builder.Assign({target}, product);
  ASSERT_FALSE(builder.Failed());

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, target, &expression, &error,
                                       TestDialect(ShaderLibraryLanguage::HLSL)))
      << error;
  EXPECT_EQ(expression, "(matrix * 2.0)");
}

// A repeated vector operand is component concatenation (vec4(a, a), a: vec2), not a broadcast:
// the one-operand spelling vec4(a) would compile in MSL by zero-filling but carries different
// components, so every operand prints.
TEST(ExprPrinterTest, PrintsEveryOperandOfARepeatedVectorConstruct) {
  ProgramIRBuilder builder = {};
  const auto xy = builder.InternValue("uv", SLType::Float2, Precision::High, IRValueKind::Local);
  const auto vec = builder.CreateConstruct(SLType::Float4, {xy, xy});
  ASSERT_NE(vec, INVALID_VALUE_ID);
  const auto target =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "value");
  ASSERT_NE(target, INVALID_VALUE_ID);
  builder.Assign({target}, vec);
  ASSERT_FALSE(builder.Failed());

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, target, &expression, &error)) << error;
  EXPECT_EQ(expression, "vec4(uv, uv)");
}

// A repeated matrix column vector is the concatenation case of matrices: the columns all print,
// which mat3(uv) cannot stand in for.
TEST(ExprPrinterTest, PrintsEveryOperandOfARepeatedMatrixConstruct) {
  ProgramIRBuilder builder = {};
  const auto column =
      builder.InternValue("col", SLType::Float3, Precision::High, IRValueKind::Local);
  const auto matrix = builder.CreateConstruct(SLType::Float3x3, {column, column, column});
  ASSERT_NE(matrix, INVALID_VALUE_ID);
  const auto target =
      builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local, "matrix");
  ASSERT_NE(target, INVALID_VALUE_ID);
  builder.Assign({target}, matrix);
  ASSERT_FALSE(builder.Failed());

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, target, &expression, &error)) << error;
  EXPECT_EQ(expression, "mat3(col, col, col)");
}

// The scalar broadcast keeps its one-operand spelling: the IR spells a splat as one repeated
// operand, and the printer must not inflate it into vec4(1.0, 1.0, 1.0, 1.0).
TEST(ExprPrinterTest, KeepsTheScalarBroadcastSpelling) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto vec = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  ASSERT_NE(vec, INVALID_VALUE_ID);
  const auto target =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "value");
  ASSERT_NE(target, INVALID_VALUE_ID);
  builder.Assign({target}, vec);
  ASSERT_FALSE(builder.Failed());

  std::string expression = {};
  std::string error = {};
  ASSERT_TRUE(AppendAnchoredExpression(builder, target, &expression, &error)) << error;
  EXPECT_EQ(expression, "vec4(1.0)");
}

TEST(ExprPrinterTest, RejectsAnInvalidValue) {
  ProgramIRBuilder builder = {};
  std::string expression = {};
  std::string error = {};
  EXPECT_FALSE(ExprPrinter::Append(builder.IR(), ValueNames{}, StagedExprs{},
                                   TestDialect(ShaderLibraryLanguage::GLSL), INVALID_VALUE_ID,
                                   &expression, &error));
  EXPECT_FALSE(error.empty());
}

}  // namespace tgfx
