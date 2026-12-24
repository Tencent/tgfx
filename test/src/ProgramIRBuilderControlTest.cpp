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
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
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
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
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
    ProgramIRBuilder::Region outerLoop(&builder, zero, bound, step, "y");
    const auto outer = outerLoop.counter();
    ASSERT_NE(outer, INVALID_VALUE_ID);
    ProgramIRBuilder::Region innerLoop(&builder, zero, bound, step, "x");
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
  ProgramIRBuilder::Region outerLoop(&builder, zero, bound, step, "y");
  ASSERT_NE(outerLoop.counter(), INVALID_VALUE_ID);
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::Region innerLoop(&builder, zero, bound, step, "x");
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
  const auto err = zero;
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::NotEqual, err, zero);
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
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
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
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::GreaterThanZero, one,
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
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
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
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
                                  builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                  "index");
    builder.CreateBreakWhen(IRConditionOp::LessEqual, zero4, zero);
  }
  EXPECT_TRUE(builder.Failed());
}

// The test compares two values of one type; a scalar against a vector has no spelling.
TEST(ProgramIRBuilderTest, RejectsVectorBranchComparisons) {
  for (auto op : {IRConditionOp::Equal, IRConditionOp::NotEqual, IRConditionOp::LessEqual}) {
    for (auto type : {SLType::Float2, SLType::Float3, SLType::Float4}) {
      ProgramIRBuilder builder;
      auto value = builder.CreateConstruct(type, {builder.CreateConstant(1.f)});
      ASSERT_FALSE(builder.Failed());
      ProgramIRBuilder::Region branch(&builder, op, value, value);
      EXPECT_FALSE(branch.opened());
      EXPECT_TRUE(builder.Failed());
    }
  }
}

TEST(ProgramIRBuilderTest, RejectsABranchTestOnTwoTypes) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = Black(&builder);
  ProgramIRBuilder::Region branch(&builder, IRConditionOp::NotEqual, zero4, zero);

  EXPECT_FALSE(branch.opened());
  EXPECT_TRUE(builder.Failed());
}

TEST(ProgramIRBuilderTest, RejectsANonIntegerLoopBound) {
  ProgramIRBuilder builder = {};
  ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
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
  ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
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
  ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0),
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
    ProgramIRBuilder::Region loop(&builder, init, builder.CreateIntConstant(4),
                                  builder.CreateIntConstant(1), "index");
  }

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("outside the stage that defined it"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAMissingLoopBound) {
  ProgramIRBuilder builder = {};
  const auto bound = INVALID_VALUE_ID;
  ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0), bound,
                                builder.CreateIntConstant(1), "index");

  EXPECT_EQ(loop.counter(), INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
}

TEST(ProgramIRBuilderTest, AcceptsAPrecomputedLoopBound) {
  ProgramIRBuilder builder = {};
  const auto state = builder.CreateIntConstant(4);
  {
    ProgramIRBuilder::Region loop(&builder, builder.CreateIntConstant(0), state,
                                  builder.CreateIntConstant(1), "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
  }
  builder.StoreColorOutput(White(&builder));
  EXPECT_FALSE(builder.Failed()) << builder.Failure();
}

TEST(ProgramIRBuilderTest, IgnoresUnrelatedHistory) {
  ProgramIRBuilder p;
  auto x = p.CreateConstant(1.f);
  for (int i = 0; i < 128; ++i) p.CreateBinary(IRBinaryOp::Add, x, x);
  auto i = p.CreateIntConstant(1);
  ProgramIRBuilder::Region loop(&p, i, i, i, "i", {x});
  auto result = loop.finish({loop.argument(0)});
  ASSERT_EQ(result.size(), 1u);
  size_t n = 0;
  for (const auto& node : p.IR().fragment.nodes)
    if (node.kind == IRNodeKind::LoopArg) ++n;
  EXPECT_EQ(n, 1u);
}
TEST(ProgramIRBuilderTest, RejectsMissingResultOrWrongType) {
  for (bool missing : {false, true}) {
    ProgramIRBuilder p;
    auto x = p.CreateConstant(1.f);
    auto i = p.CreateIntConstant(1);
    ProgramIRBuilder::Region branch(&p, IRConditionOp::GreaterThanZero, x, INVALID_VALUE_ID, {x});
    if (missing) branch.finish({});
    else
      branch.finish({i});
    EXPECT_TRUE(p.Failed());
  }
}
TEST(ProgramIRBuilderTest, RejectsSamplerState) {
  ProgramIRBuilder p;
  auto tex = p.AddSampler({"s", SLType::Texture2DSampler, 0});
  auto i = p.CreateIntConstant(1);
  ProgramIRBuilder::Region loop(&p, i, i, i, "i", {tex});
  EXPECT_FALSE(loop.opened());
  EXPECT_TRUE(p.Failed());
}
TEST(ProgramIRBuilderTest, DistinctArgumentsShareInitialValue) {
  ProgramIRBuilder p;
  auto x = p.CreateConstant(1.f);
  auto i = p.CreateIntConstant(1);
  ProgramIRBuilder::Region loop(&p, i, i, i, "i", {x, x});
  auto a = loop.argument(0), b = loop.argument(1);
  EXPECT_NE(a, b);
  p.CreateBreakWhen(IRConditionOp::Equal, a, b, {x, a});
  auto result = loop.finish({b, a});
  ASSERT_EQ(result.size(), 2u);
  const auto& stage = p.IR().fragment;
  const auto end = p.IR().values[result[0]].definition - 1;
  const auto yields = OperandsOf(stage, stage.nodes[end]);
  ASSERT_EQ(yields.size(), 2u);
  EXPECT_EQ(yields[0], b);
  EXPECT_EQ(yields[1], a);
  const auto exits = OperandsOf(stage, stage.nodes[end - 1]);
  ASSERT_EQ(exits.size(), 4u);
  EXPECT_EQ(exits[2], x);
  EXPECT_EQ(exits[3], a);
  EXPECT_TRUE(OperandsOfValue(p, result[0]).empty());
  EXPECT_TRUE(OperandsOfValue(p, result[1]).empty());
  p.StoreColorOutput(Black(&p));
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(p.IR(), &error)) << error;
}
TEST(ProgramIRBuilderTest, RejectsBreakWithMissingState) {
  ProgramIRBuilder p;
  auto x = p.CreateConstant(1.f);
  auto i = p.CreateIntConstant(1);
  ProgramIRBuilder::Region loop(&p, i, i, i, "i", {x});
  p.CreateBreakWhen(x);
  EXPECT_TRUE(p.Failed());
}

// A constant created inside a region belongs to it, so a request from outside must mint a new value
// instead of reading the cached one the scope rule forbids.
TEST(ProgramIRBuilderTest, MintsANewConstantOutsideTheRegionThatCreatedIt) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::NotEqual, one, zero);
    ASSERT_TRUE(branch.opened());
    inner = builder.CreateConstant(0.5f);
  }
  ASSERT_NE(inner, INVALID_VALUE_ID);
  const auto outer = builder.CreateConstant(0.5f);
  ASSERT_NE(outer, INVALID_VALUE_ID);
  EXPECT_NE(outer, inner);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {outer, outer, outer, outer}));
  EXPECT_FALSE(builder.Failed()) << builder.Failure();
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

// The cache still serves a reader the creating region can reach, and a constant created outside
// every region reaches every reader.
TEST(ProgramIRBuilderTest, ReusesAConstantWhileItsRegionIsOpen) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  const auto outside = builder.CreateConstant(0.5f);
  {
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::NotEqual, one, zero);
    ASSERT_TRUE(branch.opened());
    const auto first = builder.CreateConstant(0.5f);
    const auto second = builder.CreateConstant(0.5f);
    EXPECT_EQ(first, second);
    EXPECT_EQ(first, outside);
    const auto quarter = builder.CreateConstant(0.25f);
    EXPECT_EQ(quarter, builder.CreateConstant(0.25f));
  }
  EXPECT_EQ(builder.CreateConstant(0.5f), outside);
  EXPECT_FALSE(builder.Failed()) << builder.Failure();
}

// The int constants the loop counters and index math read follow the same rule.
TEST(ProgramIRBuilderTest, MintsANewIntConstantOutsideTheRegionThatCreatedIt) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::Region branch(&builder, IRConditionOp::NotEqual, builder.CreateIntConstant(1),
                                    builder.CreateIntConstant(0));
    ASSERT_TRUE(branch.opened());
    inner = builder.CreateIntConstant(7);
  }
  ASSERT_NE(inner, INVALID_VALUE_ID);
  const auto outer = builder.CreateIntConstant(7);
  ASSERT_NE(outer, INVALID_VALUE_ID);
  EXPECT_NE(outer, inner);
  const auto asFloat = builder.CreateConvert(outer, SLType::Float);
  ASSERT_NE(asFloat, INVALID_VALUE_ID);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {asFloat, zero, zero, zero}));
  EXPECT_FALSE(builder.Failed()) << builder.Failure();
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

}  // namespace tgfx
