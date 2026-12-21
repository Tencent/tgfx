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
#include "gtest/gtest.h"

namespace tgfx {

// ── Slots ─────────────────────────────────────────────────────────────────────────────────────

TEST(ProgramIRBuilderTest, ReadsASlotAtThePointTheReadWasWritten) {
  // A read returns the definition the slot held there, so a later write does not reach back into
  // it. This is what makes a shader's arithmetic readable without knowing how either backend
  // schedules evaluation.
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float4, "slot");
  builder.AssignSlot(slot, White(&builder));
  const auto before = builder.ReadSlot(slot);
  builder.AssignSlot(slot, Black(&builder));
  const auto after = builder.ReadSlot(slot);

  ASSERT_NE(before, INVALID_VALUE_ID);
  ASSERT_NE(after, INVALID_VALUE_ID);
  EXPECT_NE(before, after);
  EXPECT_FALSE(builder.Failed()) << builder.Failure();
}

TEST(ProgramIRBuilderTest, RejectsASlotReadBeforeItIsAssigned) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float4, "b");
  const auto read = builder.ReadSlot(slot);

  EXPECT_EQ(read, INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("the slot 'b' is read before"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsASlotFirstAssignedInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float4, "c");
  const auto one = builder.CreateConstant(1.0f);
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::GreaterThanZero, one,
                                     INVALID_VALUE_ID);
    builder.AssignSlot(slot, White(&builder));
  }

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("the slot 'c' is first assigned inside the branch"),
            std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsASlotFirstAssignedInsideALoop) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float4, "c");
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(1), builder.CreateIntConstant(1),
                                    "index");
    builder.AssignSlot(slot, White(&builder));
  }

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("the slot 'c' is first assigned inside the loop"),
            std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAWholeReadOfAPartlyAssignedSlot) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float3, "partial");
  const auto one = builder.CreateConstant(1.0f);
  builder.AssignSlotComponent(slot, SwizzleMask::X(), one);
  const auto read = builder.ReadSlot(slot);

  EXPECT_EQ(read, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("its component yz is assigned"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAComponentWriteThatWritesOneComponentTwice) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float3, "target");
  const auto one = builder.CreateConstant(1.0f);
  const auto pair = builder.CreateConstruct(SLType::Float2, {one, one});
  SwizzleMask duplicate = {};
  ASSERT_TRUE(ParseSwizzleMask("yy", &duplicate));
  builder.AssignSlotComponent(slot, duplicate, pair);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("writes one component twice"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAComponentWriteOutsideTheSlot) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float2, "target");
  const auto one = builder.CreateConstant(1.0f);
  builder.AssignSlotComponent(slot, SwizzleMask::XYZ(), one);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("has no component the assignment selects"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnAssignmentOfAnotherType) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float4, "value");
  const auto one = builder.CreateConstant(1.0f);
  const auto pair = builder.CreateConstruct(SLType::Float2, {one, one});
  builder.AssignSlot(slot, pair);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("must be Float4"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsASlotThatHoldsASampler) {
  ProgramIRBuilder builder = {};
  builder.CreateSlot(SLType::Texture2DSampler, "sampler");

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("a slot cannot hold"), std::string::npos);
}

TEST(ProgramIRBuilderTest, AnExpressionKeepsTheValueItWasCreatedWith) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float, "a");
  const auto one = builder.CreateConstant(1.0f);
  builder.AssignSlot(slot, one);
  const auto doubled =
      builder.CreateBinary(IRBinaryOp::Mul, builder.ReadSlot(slot), builder.CreateConstant(2.0f));
  builder.AssignSlot(slot, builder.CreateConstant(5.0f));

  // The expression still reads the definition it was created with.
  EXPECT_EQ(OperandsOfValue(builder, doubled)[0], one);
}

// A slot assigned before a branch may be assigned inside it and read after it: the branch closes
// with one merge value carrying both sides.
TEST(ProgramIRBuilderTest, AllowsAssigningAnOuterSlotInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  const auto err = builder.CreateSlot(SLType::Float, "err");
  builder.AssignSlot(err, one);
  const auto color = builder.CreateSlot(SLType::Float4, "color");
  builder.AssignSlot(color, White(&builder));
  const auto outside = builder.ReadSlot(color);
  ValueID inside = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, builder.ReadSlot(err),
                                     zero);
    ASSERT_TRUE(branch.opened());
    inside = Black(&builder);
    builder.AssignSlot(color, inside);
  }
  const auto merged = builder.ReadSlot(color);
  ASSERT_NE(merged, INVALID_VALUE_ID);
  EXPECT_FALSE(builder.Failed()) << builder.Failure();

  const auto* node = builder.IR().NodeOf(merged);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->kind, IRNodeKind::IfMerge);
  EXPECT_EQ(OperandsOfValue(builder, merged), (std::vector<ValueID>{outside, inside}));
}

TEST(ProgramIRBuilderTest, ALoopCarriesASlotAcrossIterations) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float4, "sum");
  const auto initial = Black(&builder);
  builder.AssignSlot(slot, initial);
  ValueID argument = INVALID_VALUE_ID;
  ValueID yield = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(3), builder.CreateIntConstant(1),
                                    "index");
    argument = builder.ReadSlot(slot);
    yield = builder.CreateBinary(IRBinaryOp::Add, argument, White(&builder));
    builder.AssignSlot(slot, yield);
  }
  const auto result = builder.ReadSlot(slot);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto* argumentNode = builder.IR().NodeOf(argument);
  ASSERT_NE(argumentNode, nullptr);
  EXPECT_EQ(argumentNode->kind, IRNodeKind::LoopArg);
  EXPECT_EQ(OperandsOfValue(builder, argument), (std::vector<ValueID>{initial}));

  const auto* resultNode = builder.IR().NodeOf(result);
  ASSERT_NE(resultNode, nullptr);
  EXPECT_EQ(resultNode->kind, IRNodeKind::LoopResult);
  // The result carries the value the loop entered with, the last yield, and nothing else: a loop
  // with no break leaves no other way out.
  EXPECT_EQ(OperandsOfValue(builder, result), (std::vector<ValueID>{initial, yield}));
}

TEST(ProgramIRBuilderTest, ABreakLeavesTheValuesTheBodyHeldAtThatPoint) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float4, "sum");
  const auto initial = Black(&builder);
  builder.AssignSlot(slot, initial);
  ValueID argument = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(3), builder.CreateIntConstant(1),
                                    "index");
    argument = builder.ReadSlot(slot);
    builder.CreateBreakWhen(IRConditionOp::GreaterThanZero, builder.CreateSwizzle(argument, "x"),
                            INVALID_VALUE_ID);
    builder.AssignSlot(slot, builder.CreateBinary(IRBinaryOp::Add, argument, White(&builder)));
  }
  const auto result = builder.ReadSlot(slot);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  // The loop result's third operand is the value the break left behind, which is the argument the
  // body had read before it wrote anything.
  const auto operands = OperandsOfValue(builder, result);
  ASSERT_EQ(operands.size(), 3u);
  EXPECT_EQ(operands[2], argument);
}

}  // namespace tgfx
