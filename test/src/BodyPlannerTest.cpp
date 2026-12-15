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

#include <algorithm>
#include <memory>
#include "ProgramIRTestUtils.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/OpValue.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/BodyPlanner.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/WGSLDialect.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(BodyPlannerTest, UniquifySeparatesValuesThatShareAName) {
  ProgramIRBuilder builder = {};
  const auto first =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "shared");
  const auto second =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "shared");
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  const auto one = builder.CreateConstant(1.0f);
  const auto splat = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.Assign({first}, splat);
  builder.Assign({second}, splat);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // The shared source is read twice, so it lands in a local first; both locals that share a debug
  // name then read it through generated names, so neither shadows the other.
  EXPECT_NE(body.find("highp vec4 v0 = vec4(1.0);\n"), std::string::npos);
  EXPECT_NE(body.find("highp vec4 v1 = v0;\n"), std::string::npos);
  EXPECT_NE(body.find("highp vec4 v2 = v0;\n"), std::string::npos);
  EXPECT_EQ(body.find("vec4 shared"), std::string::npos);
}

TEST(BodyPlannerTest, UniquifyNeverShadowsAnInterfaceName) {
  ProgramIRBuilder builder = {};
  const auto uniform =
      builder.AddUniform({"size", SLType::Float4, Precision::Default, ShaderStage::Fragment, 1});
  const auto local =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "size");
  ASSERT_NE(uniform, INVALID_VALUE_ID);
  ASSERT_NE(local, INVALID_VALUE_ID);
  const auto one = builder.CreateConstant(1.0f);
  const auto splat = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.Assign({local}, splat);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("highp vec4 v0 = vec4(1.0);\n"), std::string::npos);
  EXPECT_EQ(body.find("highp vec4 size"), std::string::npos);
}

TEST(BodyPlannerTest, UniquifyKeepsAUniqueName) {
  ProgramIRBuilder builder = {};
  const auto local =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "alpha");
  ASSERT_NE(local, INVALID_VALUE_ID);
  const auto one = builder.CreateConstant(1.0f);
  const auto splat = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.Assign({local}, splat);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("highp vec4 alpha = vec4(1.0);\n"), std::string::npos);
}

TEST(BodyPlannerTest, BodyIgnoresTheExpressionCreationOrder) {
  const auto leftFirst = PrintCreationOrderProgram(false);
  const auto rightFirst = PrintCreationOrderProgram(true);
  ASSERT_FALSE(leftFirst.empty());
  ASSERT_FALSE(rightFirst.empty());
  EXPECT_EQ(leftFirst, rightFirst);
  // The first staged operand takes the first generated name whichever build created it first.
  EXPECT_NE(leftFirst.find("highp float v0 = (a + b);\n"), std::string::npos);
  EXPECT_NE(leftFirst.find("highp float v1 = (c + d);\n"), std::string::npos);
}

TEST(BodyPlannerTest, AnInlineExpressionTakesNoName) {
  ProgramIRBuilder builder = {};
  const auto a = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "a");
  const auto b = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "b");
  const auto zero = builder.CreateConstant(0.0f);
  builder.Assign({a}, zero);
  builder.Assign({b}, zero);
  const auto shared = builder.CreateBinary(IRBinaryOp::Add, a, b);
  const auto pair = builder.CreateConstruct(SLType::Float2, {shared, shared});
  const auto first = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "p");
  const auto second = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "q");
  // Read once, so this product expands in place and must not take a generated name.
  const auto product = builder.CreateBinary(IRBinaryOp::Mul, a, b);
  const auto withProduct = builder.CreateConstruct(SLType::Float2, {product, shared});
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.Assign({first}, pair);
  builder.Assign({second}, withProduct);
  builder.StoreOutput(output, builder.CreateConstruct(SLType::Float4, {a, b, a, b}));
  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // The shared sum is the only staged value: it is v0, and nothing else is numbered.
  EXPECT_NE(body.find("highp float v0 = (a + b);\n"), std::string::npos);
  EXPECT_EQ(body.find(" v1 "), std::string::npos);
  // The single-use product stays inline.
  EXPECT_NE(body.find("vec2((a * b), v0)"), std::string::npos);
}

TEST(BodyPlannerTest, DeclaresALocalOnceAndAComponentWriteAfterItsBase) {
  ProgramIRBuilder builder = {};
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  builder.Assign({sum}, zero4);
  const auto yuv = builder.CreateValue(SLType::Float3, Precision::High, IRValueKind::Local, "yuv");
  builder.Assign({yuv, SwizzleMask::X()}, zero);
  const auto start = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(2);
  const auto step = builder.CreateIntConstant(1);
  {
    ProgramIRBuilder::ForScope loop(&builder, start, bound, step, "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    // The accumulator was declared before the loop, so this is a plain assignment inside it.
    builder.Assign({sum}, zero4);
  }
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sum);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // The shared zero vector is staged ahead of its first reader; the accumulator is declared once.
  EXPECT_NE(body.find("highp vec4 v0 = vec4(0.0);\n"), std::string::npos);
  EXPECT_NE(body.find("highp vec4 sum = v0;\n"), std::string::npos);
  EXPECT_EQ(body.find("highp vec4 sum ="), body.rfind("highp vec4 sum ="));
  // A component write cannot declare through the whole-variable form.
  EXPECT_NE(body.find("highp vec3 yuv;\n"), std::string::npos);
  EXPECT_NE(body.find("yuv.x = 0.0;\n"), std::string::npos);
  // The body writer indents every line one level, loop bodies included: the header, the indented
  // assignment and the indented closing brace, without binding the staged local's generated name.
  const auto loopHeader = body.find("for (int index = 0; index <= 2; ++index) {\n");
  ASSERT_NE(loopHeader, std::string::npos) << body;
  const auto loopAssign = body.find("\n  sum = ", loopHeader);
  ASSERT_NE(loopAssign, std::string::npos) << body;
  EXPECT_NE(body.find("\n  }\n", loopAssign), std::string::npos) << body;
}

TEST(BodyPlannerTest, StagesARepeatedCallIntoOneLocal) {
  ProgramIRBuilder builder = {};
  const auto input =
      builder.InternValue("inputColor", SLType::Float4, Precision::High, IRValueKind::Local);
  const auto kr = builder.InternValue("kr", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto kg = builder.InternValue("kg", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto kb = builder.InternValue("kb", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto luma = builder.CreateCall(OperatorID::Luma, {input, kr, kg, kb});
  ASSERT_NE(luma, INVALID_VALUE_ID);
  const auto first =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "first");
  const auto second =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "second");
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.Assign({first}, luma);
  builder.Assign({second}, luma);
  builder.StoreOutput(output, first);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("highp vec4 v0 = tgfxApplyLuma(inputColor, kr, kg, kb);\n"),
            std::string::npos);
  EXPECT_NE(body.find("highp vec4 first = v0;\n"), std::string::npos);
  EXPECT_NE(body.find("highp vec4 second = v0;\n"), std::string::npos);
  EXPECT_EQ(body.find("tgfxApplyLuma("), body.rfind("tgfxApplyLuma("));
}

TEST(BodyPlannerTest, StagesAShortExpressionWhenReadTwice) {
  ProgramIRBuilder builder = {};
  const auto color =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "color");
  const auto one = builder.CreateConstant(1.0f);
  const auto channels = builder.CreateSwizzle(color, "rgb");
  ASSERT_NE(channels, INVALID_VALUE_ID);
  const auto first = builder.CreateConstruct(SLType::Float4, {channels, one});
  const auto second = builder.CreateConstruct(SLType::Float4, {channels, one});
  const auto firstLocal =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "first");
  const auto secondLocal =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "second");
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.Assign({firstLocal}, first);
  builder.Assign({secondLocal}, second);
  builder.StoreOutput(output, firstLocal);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("highp vec3 v0 = color.xyz;\n"), std::string::npos);
  EXPECT_NE(body.find("highp vec4 first = vec4(v0, 1.0);\n"), std::string::npos);
  EXPECT_NE(body.find("highp vec4 second = vec4(v0, 1.0);\n"), std::string::npos);
}

TEST(BodyPlannerTest, KeepsASingleUseExpressionInline) {
  ProgramIRBuilder builder = {};
  const auto color =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "color");
  const auto one = builder.CreateConstant(1.0f);
  const auto channels = builder.CreateSwizzle(color, "rgb");
  ASSERT_NE(channels, INVALID_VALUE_ID);
  const auto first = builder.CreateConstruct(SLType::Float4, {channels, one});
  const auto firstLocal =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "first");
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.Assign({firstLocal}, first);
  builder.StoreOutput(output, firstLocal);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("highp vec4 first = vec4(color.xyz, 1.0);\n"), std::string::npos);
  EXPECT_EQ(body.find("= color.xyz;"), std::string::npos);
}

TEST(BodyPlannerTest, PlansDeclarationsAheadOfTheStatementThatReadsThem) {
  ProgramIRBuilder builder = {};
  const auto input =
      builder.InternValue("inputColor", SLType::Float4, Precision::High, IRValueKind::Local);
  const auto kr = builder.InternValue("kr", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto kg = builder.InternValue("kg", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto kb = builder.InternValue("kb", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto luma = builder.CreateCall(OperatorID::Luma, {input, kr, kg, kb});
  ASSERT_NE(luma, INVALID_VALUE_ID);
  const auto first =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "first");
  const auto second =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "second");
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.Assign({first}, luma);
  builder.Assign({second}, luma);
  builder.StoreOutput(output, first);

  const auto& dialect = GLSLPrinter::Dialect(false);
  const auto staged = BodyPlanner::ComputeStaged(builder.IR());
  // The call is anchored: its result is a local declared by the statement that reads the call, so
  // the staging scan no longer has to predict it.
  EXPECT_EQ(staged[luma], 0);
  const auto items = BodyPlanner::Plan(builder.IR(), dialect, staged, ShaderStage::Fragment);
  // A body-owned local is declared by its own first write, so it carries no separate declaration.
  ASSERT_EQ(items.size(), 4u);
  EXPECT_EQ(items[0].kind, BodyItemKind::DeclareLocal);
  EXPECT_EQ(items[0].declared, luma);
  EXPECT_EQ(items[0].statement.kind, IRStatementKind::Assign);
  EXPECT_EQ(items[1].kind, BodyItemKind::DeclareLocal);
  EXPECT_EQ(items[1].declared, first);
  EXPECT_EQ(items[1].statement.src, luma);
  EXPECT_EQ(items[2].kind, BodyItemKind::DeclareLocal);
  EXPECT_EQ(items[2].declared, second);
  EXPECT_EQ(items[2].statement.src, luma);
  EXPECT_EQ(items[3].kind, BodyItemKind::StoreOutput);
}

TEST(BodyPlannerTest, StagesALoopExpressionInsideTheLoop) {
  ProgramIRBuilder builder = {};
  const auto input =
      builder.InternValue("inputColor", SLType::Float4, Precision::High, IRValueKind::Local);
  const auto kr = builder.InternValue("kr", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto kg = builder.InternValue("kg", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto kb = builder.InternValue("kb", SLType::Float, Precision::High, IRValueKind::Uniform);
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(2);
  const auto step = builder.CreateIntConstant(1);
  ValueID luma = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope loop(&builder, zero, bound, step, "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    luma = builder.CreateCall(OperatorID::Luma, {input, kr, kg, kb});
    ASSERT_NE(luma, INVALID_VALUE_ID);
    const auto first =
        builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "first");
    const auto second =
        builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "second");
    builder.Assign({first}, luma);
    builder.Assign({second}, luma);
  }
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, color);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("for (int index = 0; index <= 2; ++index) {\n"
                      "  highp vec4 v0 = tgfxApplyLuma(inputColor, kr, kg, kb);\n"),
            std::string::npos);
  EXPECT_NE(body.find("highp vec4 first = v0;\n"), std::string::npos);
  EXPECT_NE(body.find("highp vec4 second = v0;\n"), std::string::npos);
  EXPECT_EQ(body.find("tgfxApplyLuma("), body.rfind("tgfxApplyLuma("));
}

}  // namespace tgfx
