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
#include "gpu/ir/ProgramIRDump.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gtest/gtest.h"

namespace tgfx {

// ── Interface declarations ────────────────────────────────────────────────────────────────────

TEST(ProgramIRBuilderTest, DeclaresInterfaceResourcesOnce) {
  ProgramIRBuilder builder = {};
  const auto attribute = builder.AddAttribute({"position", SLType::Float2, Precision::High, 0});
  const auto sameAttribute = builder.AddAttribute({"position", SLType::Float2, Precision::High, 0});
  EXPECT_EQ(attribute, sameAttribute);
  EXPECT_EQ(builder.Interface().attributes.size(), 1u);

  const auto uniform =
      builder.AddUniform({"color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  const auto sameUniform =
      builder.AddUniform({"color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  EXPECT_EQ(uniform, sameUniform);
  EXPECT_EQ(builder.Interface().uniforms.size(), 1u);

  const auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  EXPECT_EQ(builder.Interface().samplers.size(), 1u);

  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  ASSERT_NE(varying, INVALID_VALUE_ID);
  EXPECT_EQ(builder.Interface().varyings.size(), 1u);
  EXPECT_EQ(builder.Interface().attributes[0].location, 0u);
  EXPECT_EQ(builder.Interface().varyings[0].location, 0u);
  EXPECT_EQ(builder.Interface().samplers[0].binding, 0u);

  builder.StoreColorOutput(Black(&builder));
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, LaysOutUniformsWithStd140) {
  ProgramIRBuilder builder = {};
  builder.AddUniform({"u0", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  builder.AddUniform({"u1", SLType::Float, Precision::High, ShaderStage::Fragment, 1});
  builder.AddUniform({"u2", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  builder.AddUniform({"u3", SLType::Float3, Precision::High, ShaderStage::Fragment, 1});
  builder.AddUniform({"u4", SLType::Float4, Precision::High, ShaderStage::Fragment, 2});

  const auto& uniforms = builder.Interface().uniforms;
  ASSERT_EQ(uniforms.size(), 5u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[1].offset, 16u);
  EXPECT_EQ(uniforms[2].offset, 32u);
  EXPECT_EQ(uniforms[3].offset, 48u);
  // std140 packs a vec3 in 12 bytes; MSL and WGSL give it 16, which validation guards.
  EXPECT_EQ(uniforms[3].size, 12u);
  EXPECT_EQ(uniforms[4].offset, 64u);
  EXPECT_EQ(uniforms[4].arrayStride, 16u);
  EXPECT_EQ(uniforms[4].size, 32u);
  ASSERT_EQ(builder.Interface().uniformBlocks.size(), 1u);
  EXPECT_EQ(builder.Interface().uniformBlocks[0].size, 96u);
  builder.StoreColorOutput(Black(&builder));
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, LaysOutUniformArraysWithStd140) {
  ProgramIRBuilder builder = {};
  const auto id =
      builder.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 17});
  ASSERT_NE(id, INVALID_VALUE_ID);
  ASSERT_EQ(builder.Interface().uniforms.size(), 1u);
  const auto& uniform = builder.Interface().uniforms[0];
  EXPECT_EQ(uniform.type, SLType::Float4);
  EXPECT_EQ(uniform.count, 17u);
  EXPECT_EQ(uniform.offset, 0u);
  EXPECT_EQ(uniform.arrayStride, 16u);
  EXPECT_EQ(uniform.size, 272u);
  ASSERT_EQ(builder.Interface().uniformBlocks.size(), 1u);
  EXPECT_EQ(builder.Interface().uniformBlocks[0].size, 272u);

  builder.StoreColorOutput(Black(&builder));
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

// A scalar array after a four-byte member starts on the 16-byte array base alignment, not on the
// member's own alignment.
TEST(ProgramIRBuilderTest, LaysOutAScalarArrayAfterAScalar) {
  ProgramIRBuilder builder = {};
  builder.AddUniform({"a", SLType::Float, Precision::High, ShaderStage::Fragment, 1});
  builder.AddUniform({"ids", SLType::Float, Precision::High, ShaderStage::Fragment, 3});
  const auto& uniforms = builder.Interface().uniforms;
  ASSERT_EQ(uniforms.size(), 2u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[1].offset, 16u);
  EXPECT_EQ(uniforms[1].arrayStride, 16u);
  EXPECT_EQ(uniforms[1].size, 48u);
  ASSERT_EQ(builder.Interface().uniformBlocks.size(), 1u);
  EXPECT_EQ(builder.Interface().uniformBlocks[0].size, 64u);
}

TEST(ProgramIRBuilderTest, RejectsAZeroCountUniform) {
  ProgramIRBuilder builder = {};
  const auto id =
      builder.AddUniform({"empty", SLType::Float4, Precision::High, ShaderStage::Fragment, 0});

  EXPECT_EQ(id, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("zero element count"), std::string::npos);
  EXPECT_TRUE(builder.Interface().uniforms.empty());
}

TEST(ProgramIRBuilderTest, RejectsAnUnlayoutableUniform) {
  ProgramIRBuilder builder = {};
  const auto id =
      builder.AddUniform({"half", SLType::Half4, Precision::High, ShaderStage::Fragment, 1});

  EXPECT_EQ(id, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("cannot be a block member"), std::string::npos);
  EXPECT_TRUE(builder.Interface().uniforms.empty());
}

TEST(ProgramIRBuilderTest, RejectsAUniformArrayThatOverflowsTheBlock) {
  ProgramIRBuilder builder = {};
  const auto id = builder.AddUniform(
      {"huge", SLType::Float4, Precision::High, ShaderStage::Fragment, 0xFFFFFFFFu});

  EXPECT_EQ(id, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("larger than a block"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAUniformDeclaredInBothStages) {
  ProgramIRBuilder builder = {};
  const auto vertex =
      builder.AddUniform({"M", SLType::Float3x3, Precision::High, ShaderStage::Vertex, 1});
  ASSERT_NE(vertex, INVALID_VALUE_ID);
  const auto fragment =
      builder.AddUniform({"M", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});

  EXPECT_EQ(fragment, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("declared in both stages"), std::string::npos);
  EXPECT_EQ(builder.Interface().uniforms.size(), 1u);
}

TEST(ProgramIRBuilderTest, RejectsAnAttributeRedeclaredWithAnotherType) {
  ProgramIRBuilder builder = {};
  const auto first = builder.AddAttribute({"position", SLType::Float2, Precision::High, 0});
  ASSERT_NE(first, INVALID_VALUE_ID);
  const auto second = builder.AddAttribute({"position", SLType::Float3, Precision::High, 0});

  EXPECT_EQ(second, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("declared twice with different types"), std::string::npos);
  EXPECT_EQ(builder.Interface().attributes.size(), 1u);
}

TEST(ProgramIRBuilderTest, ReusesOneSlotForASamplerDeclaredTwice) {
  // One name is one sampler: the interface declares it once, so the binding the shader declares and
  // the binding the draw writes cannot drift apart on a repeat registration.
  ProgramIRBuilder builder = {};
  const auto first = builder.AddSampler({"tex", SLType::Texture2DSampler, 0});
  const auto second = builder.AddSampler({"tex", SLType::Texture2DSampler, 0});
  ASSERT_NE(first, INVALID_VALUE_ID);
  EXPECT_EQ(first, second);
  ASSERT_EQ(builder.IR().interface.samplers.size(), 1u);
  EXPECT_EQ(builder.IR().interface.samplers[0].binding, 0u);
}

TEST(ProgramIRBuilderTest, RejectsASamplerRedeclaredWithAnotherType) {
  ProgramIRBuilder builder = {};
  const auto first = builder.AddSampler({"tex", SLType::Texture2DSampler, 0});
  ASSERT_NE(first, INVALID_VALUE_ID);
  const auto second = builder.AddSampler({"tex", SLType::Texture2DRectSampler, 0});

  EXPECT_EQ(second, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("declared twice with different types"), std::string::npos);
}

TEST(ProgramIRBuilderTest, KeepsTheDeclaredAttributePrecision) {
  ProgramIRBuilder builder = {};
  const auto id = builder.AddAttribute({"position", SLType::Float2, Precision::High, 0});
  ASSERT_NE(id, INVALID_VALUE_ID);

  EXPECT_EQ(builder.Interface().attributes[0].precision, Precision::High);
  EXPECT_EQ(builder.IR().values[id].precision, Precision::High);
}

// ── Whole program ─────────────────────────────────────────────────────────────────────────────

TEST(ProgramIRBuilderTest, KeepsTheFirstFailure) {
  ProgramIRBuilder builder = {};
  builder.MarkFailed("the first failure");
  builder.MarkFailed("the second failure");
  EXPECT_EQ(builder.Failure(), "the first failure");
}

TEST(ProgramIRBuilderTest, ReportsAMissingEmitterValue) {
  ProgramIRBuilder builder = {};
  builder.ReportMissing("input value");

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("missing its input value"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAFragmentProgramWithoutAColorOutput) {
  ProgramIRBuilder builder = {};
  builder.CreateConstant(1.0f);

  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("never stores the color output"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnInterfaceTypeNoShellCanSpell) {
  // A shell used to fall back to a vec4 when a declaration's type had no spelling, which produced
  // a shader compiled against a type the upload never wrote. The validation now names the
  // declaration instead.
  ProgramIRBuilder builder = {};
  const auto attribute = builder.AddAttribute({"aPosition", SLType::Void, Precision::High, 0});
  ASSERT_NE(attribute, INVALID_VALUE_ID);
  builder.StoreColorOutput(Black(&builder));

  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("aPosition"), std::string::npos) << error;
}

TEST(ProgramIRBuilderTest, AcceptsAProgramThatOnlyStoresAColor) {
  ProgramIRBuilder builder = {};
  builder.StoreColorOutput(Black(&builder));

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

// A node the builder would never record still has to fail validation: a break whose test lost its
// second operand, and a loop header whose bound names no value.
#ifdef TGFX_TEST_ACCESS_PRIVATE
TEST(ProgramIRBuilderTest, RejectsAHandBuiltBreakWithoutASecondOperand) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    builder.CreateBreakWhen(IRConditionOp::LessEqual, zero, zero);
  }
  builder.StoreColorOutput(Black(&builder));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  auto& nodes = builder.state.ir.fragment.nodes;
  bool patched = false;
  for (auto& node : nodes) {
    if (node.kind == IRNodeKind::BreakWhen) {
      node.operandCount = 1;
      patched = true;
    }
  }
  ASSERT_TRUE(patched);

  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
}
#endif

#ifdef TGFX_TEST_ACCESS_PRIVATE
TEST(ProgramIRBuilderTest, RejectsAHandBuiltBreakWithoutItsExitValues) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto slot = builder.CreateSlot(SLType::Float4, "sum");
  builder.AssignSlot(slot, Black(&builder));
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    builder.CreateBreakWhen(zero);
  }
  builder.StoreColorOutput(builder.ReadSlot(slot));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  auto& nodes = builder.state.ir.fragment.nodes;
  bool patched = false;
  for (auto& node : nodes) {
    if (node.kind == IRNodeKind::BreakWhen) {
      // Keeps the test and drops the value the loop argument leaves with.
      node.operandCount = 1;
      patched = true;
    }
  }
  ASSERT_TRUE(patched);

  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
}
#endif

// A slot born inside a region sizes the bookkeeping of every region that is open at the time, so
// the region ends have to see it: it has no state, no value on the path that skipped the body and
// nothing written yet.
TEST(ProgramIRBuilderTest, AcceptsASlotCreatedInsideALoop) {
  ProgramIRBuilder builder = {};
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(3), builder.CreateIntConstant(1),
                                    "index");
    const auto inner = builder.CreateSlot(SLType::Float4, "inner");
    builder.AssignSlot(inner, White(&builder));
    EXPECT_NE(builder.ReadSlot(inner), INVALID_VALUE_ID);
  }
  builder.StoreColorOutput(Black(&builder));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, AcceptsASlotCreatedInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::GreaterThanZero, zero,
                                     INVALID_VALUE_ID);
    ASSERT_TRUE(branch.opened());
    const auto inner = builder.CreateSlot(SLType::Float4, "inner");
    builder.AssignSlot(inner, White(&builder));
    EXPECT_NE(builder.ReadSlot(inner), INVALID_VALUE_ID);
  }
  builder.StoreColorOutput(Black(&builder));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, AcceptsASlotCreatedInsideABranchInsideALoop) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(3), builder.CreateIntConstant(1),
                                    "index");
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::GreaterThanZero, zero,
                                     INVALID_VALUE_ID);
    ASSERT_TRUE(branch.opened());
    const auto inner = builder.CreateSlot(SLType::Float4, "inner");
    builder.AssignSlot(inner, White(&builder));
    EXPECT_NE(builder.ReadSlot(inner), INVALID_VALUE_ID);
  }
  builder.StoreColorOutput(Black(&builder));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
TEST(ProgramIRBuilderTest, RejectsAHandBuiltLoopHeaderOutsideTheValueTable) {
  ProgramIRBuilder builder = {};
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
  }
  builder.StoreColorOutput(Black(&builder));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  auto& list = builder.state.ir.fragment;
  list.operandPool[list.nodes.front().operandOffset + 1] = 9999;

  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("names a value the program does not carry"), std::string::npos) << error;
}
#endif

// A loop argument's initial value has to stand before the header: the header reads it, and the
// backends emit the nodes in order, so an initial defined after the header cannot be read there.
TEST(ProgramIRBuilderTest, ReadsALoopArgumentInitialBeforeTheHeader) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  const auto slot = builder.CreateSlot(SLType::Float4, "sum");
  builder.AssignSlotComponent(slot, SwizzleMask::X(), zero);
  builder.AssignSlotComponent(slot, SwizzleMask::Y(), one);
  builder.AssignSlotComponent(slot, SwizzleMask::Z(), zero);
  builder.AssignSlotComponent(slot, SwizzleMask::W(), one);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(3), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.AssignSlot(
        slot, builder.CreateBinary(IRBinaryOp::Add, builder.ReadSlot(slot), Black(&builder)));
  }
  builder.StoreColorOutput(builder.ReadSlot(slot));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto& program = builder.IR();
  const auto& nodes = program.fragment.nodes;
  size_t headerIndex = nodes.size();
  for (size_t index = 0; index < nodes.size(); ++index) {
    if (nodes[index].kind == IRNodeKind::ForBegin) {
      headerIndex = index;
      break;
    }
  }
  ASSERT_LT(headerIndex, nodes.size());
  size_t argumentCount = 0;
  for (size_t index = headerIndex; index < nodes.size(); ++index) {
    if (nodes[index].kind != IRNodeKind::LoopArg) {
      continue;
    }
    ++argumentCount;
    const auto initial = OperandsOf(program.fragment, nodes[index])[0];
    ASSERT_EQ(program.values[initial].kind, IRValueKind::Node);
    EXPECT_LT(program.values[initial].node, headerIndex);
  }
  EXPECT_GT(argumentCount, 0u);
}

// A build that already failed hands the break an invalid exit value: the node must not be appended,
// and the value table must not be indexed with an id it does not carry.
TEST(ProgramIRBuilderTest, StopsWritingABreakAfterAFailure) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  const auto slot = builder.CreateSlot(SLType::Float2, "pair");
  builder.AssignSlotComponent(slot, SwizzleMask::X(), zero);
  builder.AssignSlotComponent(slot, SwizzleMask::Y(), one);
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(3), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    // One component written inside the body leaves the slot with components that differ, so the
    // exit value has to be rebuilt and the rebuild fails once the build has failed.
    builder.AssignSlotComponent(slot, SwizzleMask::X(), one);
    builder.MarkFailed("the loop body failed");
    const auto nodeCount = builder.IR().fragment.nodes.size();
    builder.CreateBreakWhen(zero);
    EXPECT_EQ(builder.IR().fragment.nodes.size(), nodeCount);
  }
  EXPECT_TRUE(builder.Failed());
}

// A slot created inside a region dies with it: a read after the region closed fails where the read
// happens instead of handing out a value the closed body defined.
TEST(ProgramIRBuilderTest, RejectsAReadOfASlotCreatedInsideABranchAfterItClosed) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::GreaterThanZero, zero,
                                     INVALID_VALUE_ID);
    ASSERT_TRUE(branch.opened());
    inner = builder.CreateSlot(SLType::Float4, "inner");
    builder.AssignSlot(inner, White(&builder));
    ASSERT_NE(builder.ReadSlot(inner), INVALID_VALUE_ID);
  }
  const auto read = builder.ReadSlot(inner);
  EXPECT_EQ(read, INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("is read before its component"), std::string::npos)
      << builder.Failure();
}

TEST(ProgramIRBuilderTest, RejectsAReadOfASlotCreatedInsideALoopAfterItClosed) {
  ProgramIRBuilder builder = {};
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(3), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    inner = builder.CreateSlot(SLType::Float4, "inner");
    builder.AssignSlot(inner, White(&builder));
    ASSERT_NE(builder.ReadSlot(inner), INVALID_VALUE_ID);
  }
  const auto read = builder.ReadSlot(inner);
  EXPECT_EQ(read, INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("is read before its component"), std::string::npos)
      << builder.Failure();
}

// A matrix has no components, so a slot that carries one takes no component write: the write would
// put a scalar behind a matrix-typed slot and every later read would hand out the wrong type.
TEST(ProgramIRBuilderTest, RejectsAComponentWriteToAMatrixSlot) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto slot = builder.CreateSlot(SLType::Float3x3, "matrix");
  builder.AssignSlotComponent(slot, SwizzleMask::X(), one);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("has no components to assign"), std::string::npos)
      << builder.Failure();
}

// The dump names the variable a region value lowers to, the node that closes a region and the
// facts the printer decides a local from.
TEST(ProgramIRBuilderTest, DumpsRegionLinksAndValueFacts) {
  ProgramIRBuilder builder = {};
  const auto slot = builder.CreateSlot(SLType::Float4, "sum");
  builder.AssignSlot(slot, Black(&builder));
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(3), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.AssignSlot(
        slot, builder.CreateBinary(IRBinaryOp::Add, builder.ReadSlot(slot), Black(&builder)));
  }
  builder.StoreColorOutput(builder.ReadSlot(slot));
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  const auto dump = DumpProgramIR(builder.IR());
  EXPECT_NE(dump.find("temp=0"), std::string::npos) << dump;
  EXPECT_NE(dump.find("link="), std::string::npos) << dump;
  EXPECT_NE(dump.find("uses="), std::string::npos) << dump;
  EXPECT_NE(dump.find("flags=RegionDependent"), std::string::npos) << dump;
}

}  // namespace tgfx
