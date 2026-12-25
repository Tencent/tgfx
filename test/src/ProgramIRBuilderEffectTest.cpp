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

// ── Effects ───────────────────────────────────────────────────────────────────────────────────

TEST(ProgramIRBuilderTest, RejectsADiscardInTheVertexStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto condition = White(&builder);
  builder.CreateDiscard(condition);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsADiscardWithANarrowCondition) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto condition = builder.CreateConstruct(SLType::Float2, {one, one});
  builder.CreateDiscard(condition);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("three or four component"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAConditionalDiscardInTheVertexStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  builder.CreateDiscardWhen(builder.CreateConstant(1.0f));

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAConditionalDiscardWithoutAScalarTest) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  builder.CreateDiscardWhen(builder.CreateConstruct(SLType::Float2, {one, one}));

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("one float value"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAVaryingStoreFromTheFragmentStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  builder.SetStage(ShaderStage::Fragment);
  builder.StoreVarying(varying, White(&builder));

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("only written from the vertex stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAVaryingStoreThatTargetsANonVarying) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto uniform =
      builder.AddUniform({"color", SLType::Float4, Precision::High, ShaderStage::Vertex, 1});
  const auto one = builder.CreateConstant(1.0f);
  const auto pair = builder.CreateConstruct(SLType::Float2, {one, one});
  builder.StoreVarying(uniform, pair);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("not a varying"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAVaryingStoreOfAnotherType) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto one = builder.CreateConstant(1.0f);
  const auto rgb = builder.CreateConstruct(SLType::Float3, {one, one, one});
  builder.StoreVarying(varying, rgb);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("writes a value of another type"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnOutputStoreOfAnotherType) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto rgb = builder.CreateConstruct(SLType::Float3, {one, one, one});
  builder.StoreColorOutput(rgb);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("must be Float4"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAPositionStoreFromTheFragmentStage) {
  ProgramIRBuilder builder = {};
  builder.StorePosition(White(&builder));

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("written from the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsADestinationColorReadInTheVertexStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  EXPECT_EQ(builder.ReadDestinationColor(), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

// Every read of the framebuffer color spells the one name the shell binds, however many nodes the
// body carries.
TEST(ProgramIRBuilderTest, TwoDestinationColorReadsShareOneSpelling) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto first = builder.ReadDestinationColor();
  const auto second = builder.ReadDestinationColor();
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  EXPECT_NE(first, second);
  builder.StoreColorOutput(builder.CreateBinary(IRBinaryOp::Add, first, second));

  const auto body = PrintFragmentBody(builder.IR());
  ASSERT_FALSE(body.empty());
  // Both reads spell the same name the shell binds; neither read declares a local of its own.
  EXPECT_NE(body.find("tgfx_FragColor + tgfx_FragColor"), std::string::npos) << body;
  EXPECT_EQ(body.find("= tgfx_FragColor;"), std::string::npos) << body;
}

}  // namespace tgfx
