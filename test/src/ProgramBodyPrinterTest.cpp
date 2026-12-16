///////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <memory>
#include "ProgramIRTestUtils.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/OpValue.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/WGSLDialect.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

// A slot holding one float4, for the tests whose subject is the loop or the output around it.
ProgramIRBuilder::SlotID MakeColorSlot(ProgramIRBuilder* builder) {
  const auto zero = builder->CreateConstant(0.0f);
  const auto slot = builder->CreateSlot(SLType::Float4, "color");
  builder->AssignSlot(slot, builder->CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  return slot;
}

// The name the declaration of `initializer` takes, or an empty string when the body declares no
// such value. Reading the declaration line keeps a test off the temporary numbers the printer
// hands out, which shift whenever an earlier declaration appears.
std::string DeclaredName(const std::string& body, const std::string& initializer) {
  const auto at = body.find(initializer);
  if (at == std::string::npos) {
    return {};
  }
  const auto lineStart = body.rfind('\n', at);
  const auto lineBegin = lineStart == std::string::npos ? size_t{0} : lineStart + 1;
  const auto assign = body.rfind(" = ", at);
  if (assign == std::string::npos || assign < lineBegin) {
    return {};
  }
  const auto nameEnd = body.find_last_not_of(' ', assign - 1);
  const auto nameStart = body.find_last_of(' ', nameEnd);
  return body.substr(nameStart + 1, nameEnd - nameStart);
}

}  // namespace

TEST(ProgramBodyPrinterTest, KeepsADebugNameOnceAndGeneratesTheNext) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto two = builder.CreateConstant(2.0f);
  // The nameless expression is declared first and mints a name; the second asks for that same name,
  // so it has to generate one of its own.
  const auto nameless = builder.CreateBinary(IRBinaryOp::Add, one, one);
  const auto second = builder.CreateBinary(IRBinaryOp::Add, two, two, "v0");
  // Each operand is read twice, so both are declared.
  builder.StoreColorOutput(
      builder.CreateConstruct(SLType::Float4, {nameless, second, nameless, second}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // Both are declared, each once, and the name the second asked for is already taken.
  const auto first = DeclaredName(body, "(1.0 + 1.0);");
  const auto other = DeclaredName(body, "(2.0 + 2.0);");
  ASSERT_FALSE(first.empty()) << body;
  ASSERT_FALSE(other.empty()) << body;
  EXPECT_NE(first, other) << body;
  EXPECT_EQ(body.find("(1.0 + 1.0);"), body.rfind("(1.0 + 1.0);")) << body;
  EXPECT_EQ(body.find("(2.0 + 2.0);"), body.rfind("(2.0 + 2.0);")) << body;
}

TEST(ProgramBodyPrinterTest, ComponentWritesPrintAsOneConstructor) {
  const auto builder = MakeComponentWriteProgram();
  ASSERT_FALSE(builder->Failed()) << builder->Failure();
  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(builder->IR(), &error)) << error;

  // A slot's components are separate definitions, so the whole read rebuilds the vector from
  // them: no language ever sees a component store.
  const auto glsl = PrintFragmentBody(builder->IR());
  ASSERT_FALSE(glsl.empty());
  EXPECT_NE(glsl.find("vec3(0.0, 1.0, 2.0)"), std::string::npos) << glsl;
  EXPECT_EQ(glsl.find("yuv."), std::string::npos) << glsl;

  // The production dialect, not a copy: a WGSLPrinter change to the body spelling has to reach
  // this assertion.
  const auto wgsl = PrintFragmentBody(builder->IR(), WGSLDialect());
  ASSERT_FALSE(wgsl.empty());
  EXPECT_NE(wgsl.find("vec3<f32>(0.0, 1.0, 2.0)"), std::string::npos) << wgsl;
}

TEST(ProgramBodyPrinterTest, PrintsTheLoopStepItWasGiven) {
  ProgramIRBuilder builder = {};
  const auto color = MakeColorSlot(&builder);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(2),
                                    "index");
  }
  builder.StoreColorOutput(builder.ReadSlot(color));

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("index += 2"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, PrintsAStepOfOneAsTheShorthand) {
  ProgramIRBuilder builder = {};
  const auto color = MakeColorSlot(&builder);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
  }
  builder.StoreColorOutput(builder.ReadSlot(color));

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("++index"), std::string::npos) << body;
  EXPECT_EQ(body.find("index += 1"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, PrintsAConditionalBreakInsideALoop) {
  ProgramIRBuilder builder = {};
  const auto color = MakeColorSlot(&builder);
  const auto zero = builder.CreateConstant(0.0f);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    builder.CreateBreakWhen(zero);
  }
  builder.StoreColorOutput(builder.ReadSlot(color));

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("break;"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, AssignsTheLoopArgumentsBeforeABreak) {
  ProgramIRBuilder builder = {};
  const auto color = MakeColorSlot(&builder);
  const auto one = builder.CreateConstant(1.0f);
  const auto white = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    builder.AssignSlot(color,
                       builder.CreateBinary(IRBinaryOp::Add, builder.ReadSlot(color), white));
    builder.CreateBreakWhen(one);
  }
  builder.StoreColorOutput(builder.ReadSlot(color));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  const auto breakAt = body.find("break;");
  ASSERT_NE(breakAt, std::string::npos) << body;
  // The loop variable only learns the new value at the loop end, so the break has to write it
  // first or the loop leaves the previous iteration's value behind. The assignment the loop header
  // declares the variable with sits before the branch, so the search starts at the break's own if.
  const auto ifAt = body.rfind("if (", breakAt);
  ASSERT_NE(ifAt, std::string::npos) << body;
  const auto assignAt = body.find("color = ", ifAt);
  EXPECT_NE(assignAt, std::string::npos) << body;
  EXPECT_LT(assignAt, breakAt) << body;
}

// An argument the body has not written yet still holds its own value, which the variable already
// carries: the break writes nothing for it.
TEST(ProgramBodyPrinterTest, LeavesTheBreakBlockEmptyWhenNoArgumentChanged) {
  ProgramIRBuilder builder = {};
  const auto color = MakeColorSlot(&builder);
  const auto one = builder.CreateConstant(1.0f);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    builder.CreateBreakWhen(one);
  }
  builder.StoreColorOutput(builder.ReadSlot(color));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  const auto breakAt = body.find("break;");
  ASSERT_NE(breakAt, std::string::npos) << body;
  const auto ifAt = body.rfind("if (", breakAt);
  ASSERT_NE(ifAt, std::string::npos) << body;
  const auto assignAt = body.find(" = ", ifAt);
  EXPECT_TRUE(assignAt == std::string::npos || assignAt > breakAt) << body;
}

TEST(ProgramBodyPrinterTest, WritesOnlyTheArgumentTheBreakChanged) {
  ProgramIRBuilder builder = {};
  const auto changed = MakeColorSlot(&builder);
  const auto zero = builder.CreateConstant(0.0f);
  const auto untouched = builder.CreateSlot(SLType::Float4, "kept");
  builder.AssignSlot(untouched, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  const auto one = builder.CreateConstant(1.0f);
  const auto white = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    builder.AssignSlot(changed,
                       builder.CreateBinary(IRBinaryOp::Add, builder.ReadSlot(changed), white));
    builder.CreateBreakWhen(one);
  }
  builder.StoreColorOutput(builder.ReadSlot(untouched));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  const auto breakAt = body.find("break;");
  ASSERT_NE(breakAt, std::string::npos) << body;
  const auto ifAt = body.rfind("if (", breakAt);
  ASSERT_NE(ifAt, std::string::npos) << body;
  const auto block = body.substr(ifAt, breakAt - ifAt);
  EXPECT_NE(block.find("color = "), std::string::npos) << body;
  EXPECT_EQ(block.find("kept = "), std::string::npos) << body;
  // One member is assigned straight from the value it was declared under, so no local is staged.
  EXPECT_EQ(block.find("highp "), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, PrintsTheCounterNameTheLoopOwns) {
  ProgramIRBuilder builder = {};
  const auto color = MakeColorSlot(&builder);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(2), builder.CreateIntConstant(1),
                                    "row");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
  }
  builder.StoreColorOutput(builder.ReadSlot(color));

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("for (int row = 0; row <= 2; ++row) {"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, RecordsAndPrintsAConditionalDiscard) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto test = builder.CreateConstant(1.0f);
  builder.CreateDiscardWhen(test);
  const auto zero = builder.CreateConstant(0.0f);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("if (1.0 > 0.0) {\n"), std::string::npos) << body;
  EXPECT_NE(body.find("discard;"), std::string::npos) << body;
}

TEST(ProgramBodyPrinterTest, DeclaresAHalfLocalTheBodyCanSpell) {
  ProgramIRBuilder builder = {};
  const auto half = builder.CreateSlot(SLType::Half2, "halfLocal");
  const auto zero = builder.CreateConstant(0.0f);
  builder.AssignSlot(half, builder.CreateConstruct(SLType::Half2, {zero, zero}));
  {
    // A slot becomes a local when a region carries it: the loop argument is declared ahead of the
    // loop under the slot's name.
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(2), builder.CreateIntConstant(1),
                                    "index");
    builder.ReadSlot(half);
  }
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // GLSL has no half type, so the local keeps its declaration under the precision prefix; the
  // other languages spell the half type directly.
  EXPECT_NE(body.find("highp vec2 halfLocal = vec2(0.0);\n"), std::string::npos) << body;
}

// A branch prints as an if statement around its body, with the test spelled as the comparison the
// node carries. The slot the branch changes is declared ahead of the branch with the value it
// holds outside it, and assigned inside it.
TEST(ProgramBodyPrinterTest, PrintsABranchOnANotEqualTest) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  const auto err = builder.CreateSlot(SLType::Float, "err");
  builder.AssignSlot(err, one);
  const auto color = builder.CreateSlot(SLType::Float4, "color");
  builder.AssignSlot(color, builder.CreateConstruct(SLType::Float4, {one, one, one, one}));
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, builder.ReadSlot(err),
                                     zero);
    ASSERT_TRUE(branch.opened());
    builder.AssignSlot(color, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  }
  builder.StoreColorOutput(builder.ReadSlot(color));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  // A slot read outside every block prints as the definition it holds, so the test reads the
  // constant it was assigned.
  EXPECT_NE(body.find("if (1.0 != 0.0) {\n"), std::string::npos) << body;
  EXPECT_NE(body.find("highp vec4 color = vec4(1.0);\n"), std::string::npos) << body;
  EXPECT_NE(body.find("color = vec4(0.0);\n  }\n"), std::string::npos) << body;
}

// A branch body keeps the one indentation every statement of the body carries, the way a loop
// body and a conditional discard do, so a branch adds no level of its own.
TEST(ProgramBodyPrinterTest, KeepsTheBodyIndentationInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto err = builder.CreateSlot(SLType::Float, "err");
  builder.AssignSlot(err, zero);
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, builder.ReadSlot(err),
                                     zero);
    ASSERT_TRUE(branch.opened());
    builder.CreateDiscardWhen(zero);
  }
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("if (0.0 != 0.0) {\n  if (0.0 > 0.0) {\n    discard;\n  }\n  }\n"),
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
  const auto one = builder.CreateConstant(1.0f);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {smaller, larger, one, one}));

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("min(0.25, 0.75)"), std::string::npos) << body;
  EXPECT_NE(body.find("max(0.25, 0.75)"), std::string::npos) << body;
}

// Every two-operand test spells its own comparison, so the printed test names both operands. The
// slot the loop carries prints as the loop argument the body reads.
TEST(ProgramBodyPrinterTest, PrintsTheTwoOperandConditionalTests) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto weight = builder.CreateSlot(SLType::Float, "weight");
  builder.AssignSlot(weight, zero);
  const auto sum = builder.CreateSlot(SLType::Float4, "sum");
  builder.AssignSlot(sum, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    const auto current = builder.ReadSlot(weight);
    builder.CreateBreakWhen(IRConditionOp::LessEqual, current, zero);
    builder.CreateBreakWhen(IRConditionOp::Equal, current, zero);
    builder.CreateBreakWhen(IRConditionOp::NotEqual, current, zero);
  }
  builder.StoreColorOutput(builder.ReadSlot(sum));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  EXPECT_NE(body.find("weight <= 0.0"), std::string::npos) << body;
  EXPECT_NE(body.find("weight == 0.0"), std::string::npos) << body;
  EXPECT_NE(body.find("weight != 0.0"), std::string::npos) << body;
}

// A value is declared where its node stands, so the statement that reads it first can be the
// right operand of a conditional: the declaration comes before the test, never after it.
TEST(ProgramBodyPrinterTest, DeclaresAValueBeforeTheStatementThatReadsItFirst) {
  ProgramIRBuilder builder = {};
  const auto two = builder.CreateConstant(2.0f);
  const auto x = builder.CreateSlot(SLType::Float, "x");
  builder.AssignSlot(x, two);
  const auto squared =
      builder.CreateBinary(IRBinaryOp::Mul, builder.ReadSlot(x), builder.ReadSlot(x));
  const auto y = builder.CreateSlot(SLType::Float, "y");
  builder.AssignSlot(y, two);
  // The first reader of the expression is a conditional discard's right operand.
  builder.CreateDiscardWhen(IRConditionOp::NotEqual, builder.ReadSlot(y), squared);
  builder.StoreColorOutput(
      builder.CreateConstruct(SLType::Float4, {squared, squared, squared, squared}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  const auto declaration = body.find("= (2.0 * 2.0);");
  ASSERT_NE(declaration, std::string::npos) << body;
  EXPECT_LT(declaration, body.find("if (")) << body;
}

// An expression keeps the value its operands had when it was created: a later assignment to the
// slot it read cannot reach it.
TEST(ProgramBodyPrinterTest, AnExpressionKeepsTheValueItWasCreatedWith) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float, "a");
  builder.AssignSlot(slot, builder.CreateConstant(1.0f));
  const auto doubled =
      builder.CreateBinary(IRBinaryOp::Mul, builder.ReadSlot(slot), builder.CreateConstant(2.0f));
  builder.AssignSlot(slot, builder.CreateConstant(5.0f));
  builder.StoreColorOutput(
      builder.CreateConstruct(SLType::Float4, {doubled, doubled, doubled, doubled}));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("(1.0 * 2.0)"), std::string::npos) << body;
  EXPECT_EQ(body.find("(5.0 * 2.0)"), std::string::npos) << body;
}

// Two discards pin their source in two different locals, so no body declares one name twice.
TEST(ProgramBodyPrinterTest, TwoDiscardsDoNotShareOneLocalName) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto source = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.CreateDiscard(source);
  builder.CreateDiscard(source);
  builder.StoreColorOutput(source);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("discardSource ="), std::string::npos) << body;
  EXPECT_NE(body.find("discardSource1 ="), std::string::npos) << body;
  EXPECT_EQ(body.find("discardSource ="), body.rfind("discardSource =")) << body;
}

// A loop argument whose name is the one the discard would pin keeps its own declaration, and the
// pinned local takes the next free spelling.
TEST(ProgramBodyPrinterTest, APinnedNameYieldsToALocalThatCarriesIt) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto slot = builder.CreateSlot(SLType::Float4, "discardSource");
  builder.AssignSlot(slot, builder.CreateConstruct(SLType::Float4, {one, one, one, one}));
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(2), builder.CreateIntConstant(1),
                                    "index");
    builder.CreateDiscard(builder.ReadSlot(slot));
  }
  builder.StoreColorOutput(builder.ReadSlot(slot));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  EXPECT_NE(body.find("discardSource1 ="), std::string::npos) << body;
  EXPECT_EQ(body.find("discardSource ="), body.rfind("discardSource =")) << body;
  EXPECT_EQ(body.find("discardSource1 ="), body.rfind("discardSource1 =")) << body;
}

}  // namespace tgfx
