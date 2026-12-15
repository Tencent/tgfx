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

TEST(ProgramBodyPrinterTest, UniquifySkipsANameAnotherValueKept) {
  ProgramIRBuilder builder = {};
  const auto kept = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "v0");
  const auto nameless = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local);
  ASSERT_NE(kept, INVALID_VALUE_ID);
  ASSERT_NE(nameless, INVALID_VALUE_ID);
  // Two distinct single-use sources, so neither expression is staged.
  const auto one = builder.CreateConstant(1.0f);
  const auto first = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  const auto two = builder.CreateConstant(2.0f);
  const auto second = builder.CreateConstruct(SLType::Float4, {two, two, two, two});
  builder.Assign({nameless}, first);
  builder.Assign({kept}, second);

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // The later declaration keeps v0, so the earlier nameless local must skip it.
  EXPECT_NE(body.find("highp vec4 v1 = vec4(1.0);\n"), std::string::npos);
  EXPECT_NE(body.find("highp vec4 v0 = vec4(2.0);\n"), std::string::npos);
  EXPECT_EQ(body.find("highp vec4 v0 ="), body.rfind("highp vec4 v0 ="));
}

TEST(ProgramBodyPrinterTest, RebuildsTheWholeVectorWhenASwizzleCannotBeAssigned) {
  const auto builder = MakeComponentStoreProgram();
  ASSERT_FALSE(builder->Failed()) << builder->Failure();
  const auto& program = builder->IR();
  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(program, &error)) << error;

  const auto glsl = PrintFragmentBody(program);
  ASSERT_FALSE(glsl.empty());
  EXPECT_NE(glsl.find("yuv.yz = chroma;\n"), std::string::npos)
      << "a language with assignable swizzles keeps the direct store";

  // The production dialect, not a copy: a WGSLPrinter change to the body spelling has to reach
  // this assertion.
  const auto wgsl = PrintFragmentBody(program, WGSLDialect());
  ASSERT_FALSE(wgsl.empty());
  EXPECT_EQ(wgsl.find("yuv.yz ="), std::string::npos) << wgsl;
  // The source is read into a local of its own exactly once, and the whole vector is rebuilt from
  // it: the shape is asserted, not the generated local's name.
  const auto sourceRead = wgsl.find("= chroma;");
  ASSERT_NE(sourceRead, std::string::npos) << wgsl;
  EXPECT_EQ(wgsl.find("= chroma;", sourceRead + 1), std::string::npos)
      << "the component source must be evaluated once";
  EXPECT_NE(wgsl.find("yuv = vec3<f32>("), std::string::npos) << wgsl;
}

TEST(ProgramBodyPrinterTest, PrintsTheLoopStepItWasGiven) {
  ProgramIRBuilder builder = {};
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  builder.Assign({sum}, zero4);
  const auto start = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(2);
  { ProgramIRBuilder::ForScope loop(&builder, start, bound, step, "index"); }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sum);

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("index += 2"), std::string::npos);
}

TEST(ProgramBodyPrinterTest, PrintsAStepOfOneAsTheShorthand) {
  ProgramIRBuilder builder = {};
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  builder.Assign({sum}, zero4);
  const auto start = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  { ProgramIRBuilder::ForScope loop(&builder, start, bound, step, "index"); }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sum);

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("++index"), std::string::npos);
  EXPECT_EQ(body.find("index += 1"), std::string::npos);
}

TEST(ProgramBodyPrinterTest, PrintsAConditionalBreakInsideALoop) {
  ProgramIRBuilder builder = {};
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  builder.Assign({sum}, zero4);
  const auto start = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  {
    ProgramIRBuilder::ForScope loop(&builder, start, bound, step, "index");
    builder.CreateBreakWhen(zero);
  }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sum);

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("break;"), std::string::npos);
}

TEST(ProgramBodyPrinterTest, PrintsTheCounterNameTheLoopOwns) {
  ProgramIRBuilder builder = {};
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(2);
  const auto step = builder.CreateIntConstant(1);
  {
    ProgramIRBuilder::ForScope loop(&builder, zero, bound, step, "row");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
  }
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sum);

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("for (int row = 0; row <= 2; ++row) {"), std::string::npos);
}

TEST(ProgramBodyPrinterTest, RecordsAndPrintsAConditionalDiscard) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto test = builder.CreateConstant(1.0f);
  builder.CreateDiscardWhen(test);
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  const auto zero = builder.CreateConstant(0.0f);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  ASSERT_FALSE(builder.Failed());

  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("if (1.0 > 0.0) {\n"), std::string::npos) << body;
  EXPECT_NE(body.find("discard;"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, DeclaresAHalfLocalTheBodyCanSpell) {
  ProgramIRBuilder builder = {};
  const auto half =
      builder.CreateValue(SLType::Half2, Precision::High, IRValueKind::Local, "halfLocal");
  ASSERT_NE(half, INVALID_VALUE_ID);
  const auto zero = builder.CreateConstant(0.0f);
  const auto pair = builder.CreateConstruct(SLType::Half2, {zero, zero});
  ASSERT_NE(pair, INVALID_VALUE_ID);
  builder.Assign({half}, pair);
  ASSERT_FALSE(builder.Failed());

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // GLSL has no half type, so the local keeps its declaration under the precision prefix; the
  // other languages spell the half type directly. The one-scalar constructor prints in its splat
  // form, the shape the type rules admit.
  EXPECT_NE(body.find("highp vec2 halfLocal = vec2(0.0);\n"), std::string::npos) << body;
}

// A branch prints as an if statement around its body, with the test spelled as the comparison the
// statement carries.
TEST(ProgramBodyPrinterTest, PrintsABranchOnANotEqualTest) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  const auto err = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "err");
  builder.Assign({err}, one);
  const auto color =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "color");
  builder.Assign({color}, builder.CreateConstruct(SLType::Float4, {one, one, one, one}));
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, err, zero);
    ASSERT_TRUE(branch.opened());
    builder.Assign({color}, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, color);

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("if (err != 0.0) {\n"), std::string::npos) << body;
  EXPECT_NE(body.find("color = vec4(0.0);\n  }\n"), std::string::npos) << body;
}

// A branch body keeps the one indentation every statement of the body carries, the way a loop
// body and a conditional discard do, so a branch adds no level of its own.
TEST(ProgramBodyPrinterTest, KeepsTheBodyIndentationInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto err = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "err");
  builder.Assign({err}, zero);
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, err, zero);
    ASSERT_TRUE(branch.opened());
    builder.CreateDiscardWhen(zero);
  }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("if (err != 0.0) {\n  if (0.0 > 0.0) {\n    discard;\n  }\n  }\n"),
            std::string::npos)
      << body;
}

TEST(ProgramBodyPrinterTest, PrintsAScalarMinAndMax) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto left = builder.CreateConstant(0.25f);
  const auto right = builder.CreateConstant(0.75f);
  const auto smaller = builder.CreateBinary(IRBinaryOp::Min, left, right);
  const auto larger = builder.CreateBinary(IRBinaryOp::Max, left, right);
  ASSERT_NE(smaller, INVALID_VALUE_ID);
  ASSERT_NE(larger, INVALID_VALUE_ID);
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  const auto one = builder.CreateConstant(1.0f);
  builder.StoreOutput(output, builder.CreateConstruct(SLType::Float4, {smaller, larger, one, one}));

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("min(0.25, 0.75)"), std::string::npos);
  EXPECT_NE(body.find("max(0.25, 0.75)"), std::string::npos);
}

// Every two-operand test spells its own comparison, so the printed test names both operands.
TEST(ProgramBodyPrinterTest, PrintsTheTwoOperandConditionalTests) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto weight =
      builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "weight");
  builder.Assign({weight}, zero);
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  builder.Assign({sum}, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.CreateBreakWhen(IRConditionOp::LessEqual, weight, zero);
    builder.CreateBreakWhen(IRConditionOp::Equal, weight, zero);
    builder.CreateBreakWhen(IRConditionOp::NotEqual, weight, zero);
  }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sum);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find(" <= 0.0"), std::string::npos) << body;
  EXPECT_NE(body.find(" == 0.0"), std::string::npos) << body;
  EXPECT_NE(body.find(" != 0.0"), std::string::npos) << body;
}

}  // namespace tgfx
