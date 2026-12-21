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

#include "ProgramIRTestUtils.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gtest/gtest.h"

namespace tgfx {

// ── Control and scope ─────────────────────────────────────────────────────────────────────────

TEST(ProgramIRBuilderTest, RejectsCounterUseAfterTheLoop) {
  ProgramIRBuilder builder = {};
  ValueID counter = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    counter = loop.counter();
  }
  ASSERT_NE(counter, INVALID_VALUE_ID);

  const auto converted = builder.CreateConvert(counter, SLType::Float);
  EXPECT_EQ(converted, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("outside the scope that defines it"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsALoopBodyValueUsedAfterTheLoop) {
  ProgramIRBuilder builder = {};
  ValueID tap = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    tap = White(&builder);
  }
  const auto nodeCount = builder.IR().fragment.nodes.size();
  builder.StoreColorOutput(tap);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("outside the scope that defines it"), std::string::npos);
  EXPECT_EQ(builder.IR().fragment.nodes.size(), nodeCount);
}

TEST(ProgramIRBuilderTest, AcceptsTheOuterCounterInANestedLoop) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  {
    ProgramIRBuilder::ForScope outerLoop(&builder, zero, bound, step, "y");
    const auto outer = outerLoop.counter();
    ASSERT_NE(outer, INVALID_VALUE_ID);
    ProgramIRBuilder::ForScope innerLoop(&builder, zero, bound, step, "x");
    ASSERT_NE(innerLoop.counter(), INVALID_VALUE_ID);
    const auto converted = builder.CreateConvert(outer, SLType::Float);
    ASSERT_NE(converted, INVALID_VALUE_ID);
  }
  builder.StoreColorOutput(White(&builder));

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, RejectsTheInnerCounterAfterTheInnerLoop) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  ProgramIRBuilder::ForScope outerLoop(&builder, zero, bound, step, "y");
  ASSERT_NE(outerLoop.counter(), INVALID_VALUE_ID);
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope innerLoop(&builder, zero, bound, step, "x");
    inner = innerLoop.counter();
    ASSERT_NE(inner, INVALID_VALUE_ID);
  }

  const auto converted = builder.CreateConvert(inner, SLType::Float);
  EXPECT_EQ(converted, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("outside the scope that defines it"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAValueCreatedInsideABranchAndReadAfterIt) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto err = builder.CreateSlot(SLType::Float, "err");
  builder.AssignSlot(err, zero);
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, builder.ReadSlot(err),
                                     zero);
    ASSERT_TRUE(branch.opened());
    inner = White(&builder);
  }
  builder.CreateBinary(IRBinaryOp::Add, inner, zero);
  EXPECT_NE(builder.Failure().find("outside the scope that defines it"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAValueReadFromTheOtherStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto edge = builder.CreateConstruct(
      SLType::Float2, {builder.CreateConstant(1.0f), builder.CreateConstant(2.0f)});
  builder.SetStage(ShaderStage::Fragment);
  const auto result = builder.CreateSwizzle(edge, "xy");

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("outside the stage that defined it"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAStageSwitchInsideALoop) {
  // A loop lives in one stage's list, so a switch inside its body would leave the begin and the end
  // in different lists. The builder refuses the switch instead of policing the pairing later.
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.SetStage(ShaderStage::Fragment);
    EXPECT_TRUE(builder.Failed());
  }
  EXPECT_NE(builder.Failure().find("cannot change inside a loop or a branch"), std::string::npos);
  // The loop opened in the vertex list and the refused switch left it there.
  EXPECT_TRUE(builder.IR().fragment.nodes.empty());
  const auto& vertexNodes = builder.IR().vertex.nodes;
  ASSERT_EQ(std::count_if(vertexNodes.begin(), vertexNodes.end(),
                          [](const IRNode& node) { return node.kind == IRNodeKind::ForBegin; }),
            1);
}

TEST(ProgramIRBuilderTest, RejectsAStageSwitchInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::GreaterThanZero, one,
                                     INVALID_VALUE_ID);
    ASSERT_TRUE(branch.opened());
    builder.SetStage(ShaderStage::Vertex);
  }
  EXPECT_NE(builder.Failure().find("cannot change inside a loop or a branch"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsABreakOutsideEveryLoop) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  builder.CreateBreakWhen(zero);
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("no open loop"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsANonScalarBreakTest) {
  ProgramIRBuilder builder = {};
  const auto zero4 = Black(&builder);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    builder.CreateBreakWhen(zero4);
  }
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("one float value"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsATwoOperandBreakTestOnTwoTypes) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = Black(&builder);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    builder.CreateBreakWhen(IRConditionOp::LessEqual, zero4, zero);
  }
  EXPECT_TRUE(builder.Failed());
}

// The test compares two values of one type; a scalar against a vector has no spelling.
TEST(ProgramIRBuilderTest, RejectsABranchTestOnTwoTypes) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = Black(&builder);
  ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, zero4, zero);

  EXPECT_FALSE(branch.opened());
  EXPECT_TRUE(builder.Failed());
}

TEST(ProgramIRBuilderTest, RejectsANonIntegerLoopBound) {
  ProgramIRBuilder builder = {};
  ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateConstant(4.0f), builder.CreateIntConstant(1),
                                  "index");

  EXPECT_EQ(loop.counter(), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("integer bound"), std::string::npos);
  const auto& nodes = builder.IR().fragment.nodes;
  EXPECT_EQ(std::count_if(nodes.begin(), nodes.end(),
                          [](const IRNode& node) { return node.kind == IRNodeKind::ForBegin; }),
            0);
}

TEST(ProgramIRBuilderTest, RejectsAZeroLoopStep) {
  ProgramIRBuilder builder = {};
  ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(4), builder.CreateIntConstant(0),
                                  "index");

  EXPECT_EQ(loop.counter(), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("positive int"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsANonConstantLoopStep) {
  ProgramIRBuilder builder = {};
  const auto uniform =
      builder.AddUniform({"step", SLType::Int, Precision::High, ShaderStage::Fragment, 1});
  ASSERT_NE(uniform, INVALID_VALUE_ID);
  ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(4), uniform, "index");

  EXPECT_EQ(loop.counter(), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("positive int constant"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsALoopHeaderFromTheOtherStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto init = builder.CreateIntConstant(0);
  builder.SetStage(ShaderStage::Fragment);
  {
    ProgramIRBuilder::ForScope loop(&builder, init, builder.CreateIntConstant(4),
                                    builder.CreateIntConstant(1), "index");
  }

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("outside the stage that defined it"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsALoopHeaderThatReadsASlotTheBodyAssigns) {
  // The bound reads a slot the loop body is the only writer of: the slot has no definition when
  // the header is built, so the read fails there.
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Int, "bound");
  ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0), builder.ReadSlot(slot),
                                  builder.CreateIntConstant(1), "index");

  EXPECT_EQ(loop.counter(), INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
}

TEST(ProgramIRBuilderTest, AcceptsALoopHeaderThatReadsASlotAssignedBeforeTheLoop) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Int, "bound");
  builder.AssignSlot(slot, builder.CreateIntConstant(4));
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0), builder.ReadSlot(slot),
                                    builder.CreateIntConstant(1), "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
  }
  builder.StoreColorOutput(White(&builder));
  EXPECT_FALSE(builder.Failed()) << builder.Failure();
}

}  // namespace tgfx
