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

#include <functional>
#include "ProgramIRTestUtils.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

// The operands of the node that defines a value, in the stage's own list.
std::vector<ValueID> OperandsOfValue(const ProgramIRBuilder& builder, ValueID value) {
  const auto& program = builder.IR();
  const auto* node = program.NodeOf(value);
  if (node == nullptr) {
    return {};
  }
  const auto operands = OperandsOf(program.Stage(program.values[value].stage), *node);
  return {operands.begin(), operands.end()};
}

ValueID White(ProgramIRBuilder* builder) {
  const auto one = builder->CreateConstant(1.0f);
  return builder->CreateConstruct(SLType::Float4, {one, one, one, one});
}

ValueID Black(ProgramIRBuilder* builder) {
  const auto zero = builder->CreateConstant(0.0f);
  return builder->CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
}

}  // namespace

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

// ── Pure nodes ────────────────────────────────────────────────────────────────────────────────

TEST(ProgramIRBuilderTest, BuildsATypedCallAndStoresTheResult) {
  ProgramIRBuilder builder = {};
  const auto input = builder.CreateSlot(SLType::Float4, "inputColor");
  builder.AssignSlot(input, White(&builder));
  const auto kr = builder.CreateConstant(0.299f);
  const auto kg = builder.CreateConstant(0.587f);
  const auto kb = builder.CreateConstant(0.114f);
  const auto source = builder.ReadSlot(input);

  const auto result = builder.CreateCall(OperatorID::Luma, {source, kr, kg, kb});
  ASSERT_NE(result, INVALID_VALUE_ID);
  builder.StoreColorOutput(result);

  std::string error;
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  const auto* node = builder.IR().NodeOf(result);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->kind, IRNodeKind::Call);
  EXPECT_EQ(static_cast<OperatorID>(node->aux), OperatorID::Luma);
  EXPECT_EQ(OperandsOfValue(builder, result), (std::vector<ValueID>{source, kr, kg, kb}));
  // The call stands where it was created: no statement has to read it into storage.
  const auto& nodes = builder.IR().fragment.nodes;
  ASSERT_FALSE(nodes.empty());
  EXPECT_EQ(nodes.back().kind, IRNodeKind::StoreColorOutput);
  EXPECT_EQ(OperandsOf(builder.IR().fragment, nodes.back())[0], result);
}

TEST(ProgramIRBuilderTest, KeepsFloatConstantsAsBits) {
  ProgramIRBuilder builder = {};
  const auto value = builder.CreateConstant(0.1f);
  ASSERT_NE(value, INVALID_VALUE_ID);
  const auto* node = builder.IR().NodeOf(value);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->kind, IRNodeKind::ConstFloat);
  EXPECT_EQ(node->aux, FloatBits(0.1f));
}

TEST(ProgramIRBuilderTest, RecordsBuiltinReads) {
  ProgramIRBuilder builder = {};
  const auto fragCoord = builder.CreateBuiltin(IRBuiltin::FragCoord);
  ASSERT_NE(fragCoord, INVALID_VALUE_ID);
  const auto* node = builder.IR().NodeOf(fragCoord);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->kind, IRNodeKind::Builtin);
  EXPECT_EQ(static_cast<IRBuiltin>(node->aux), IRBuiltin::FragCoord);
  const auto* name = builder.IR().DebugNameOf(fragCoord);
  ASSERT_NE(name, nullptr);
  EXPECT_EQ(*name, "gl_FragCoord");

  builder.StoreColorOutput(fragCoord);
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, RecordsATextureReadWithItsSamplerType) {
  ProgramIRBuilder builder = {};
  const auto sampler = builder.AddSampler({"dst", SLType::Texture2DRectSampler, 0});
  const auto one = builder.CreateConstant(1.0f);
  const auto coordinate = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto sample = builder.CreateTextureSample(sampler, coordinate);

  ASSERT_NE(sample, INVALID_VALUE_ID);
  const auto* node = builder.IR().NodeOf(sample);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->kind, IRNodeKind::Sample);
  EXPECT_EQ(static_cast<SLType>(node->aux), SLType::Texture2DRectSampler);
  EXPECT_EQ(builder.IR().values[sample].type, SLType::Float4);
}

TEST(ProgramIRBuilderTest, DerivesTheSwizzleWidthFromItsMask) {
  ProgramIRBuilder builder = {};
  const auto source = White(&builder);
  const auto rgb = builder.CreateSwizzle(source, "xyz");

  ASSERT_NE(rgb, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[rgb].type, SLType::Float3);
  builder.StoreColorOutput(source);
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, RejectsAnOverlongSwizzle) {
  ProgramIRBuilder builder = {};
  const auto source = White(&builder);
  const auto result = builder.CreateSwizzle(source, "xyzwx");

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("one to four components"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsSwizzleOfAMatrix) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto matrix =
      builder.CreateConstruct(SLType::Float3x3, {one, one, one, one, one, one, one, one, one});
  const auto result = builder.CreateSwizzle(matrix, "x");

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("scalar or vector operand"), std::string::npos);
}

// A scalar has one component, so selecting it is the scalar itself: no node and nothing to print.
TEST(ProgramIRBuilderTest, ASingleComponentOfAScalarIsTheScalarItself) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  EXPECT_EQ(builder.CreateSwizzle(one, "x"), one);
  EXPECT_EQ(builder.CreateSwizzle(one, SwizzleMask::X()), one);
  EXPECT_FALSE(builder.Failed());
}

TEST(ProgramIRBuilderTest, RejectsIncompleteConstruct) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto two = builder.CreateConstant(2.0f);
  const auto result = builder.CreateConstruct(SLType::Float4, {one, two});

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("operands supply 2"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsASingleScalarMatrixConstructor) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto matrix = builder.CreateConstruct(SLType::Float3x3, {one});

  EXPECT_EQ(matrix, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("columns or one scalar per component"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAMixedMatrixConstructor) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto column = builder.CreateConstruct(SLType::Float3, {one, one, one});
  const auto matrix = builder.CreateConstruct(SLType::Float3x3, {one, column, column});

  EXPECT_EQ(matrix, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("columns or one scalar per component"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsBinaryOperandShapeMismatch) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto left = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto right = builder.CreateConstruct(SLType::Float3, {one, one, one});
  const auto result = builder.CreateBinary(IRBinaryOp::Add, left, right);

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("operand 1"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsBinaryMixOfIntegerAndFloat) {
  ProgramIRBuilder builder = {};
  const auto integer = builder.CreateIntConstant(1);
  const auto number = builder.CreateConstant(1.0f);
  const auto result = builder.CreateBinary(IRBinaryOp::Add, integer, number);

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("mixes an integer"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsMatrixDivision) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto matrix =
      builder.CreateConstruct(SLType::Float3x3, {one, one, one, one, one, one, one, one, one});
  const auto result = builder.CreateBinary(IRBinaryOp::Div, matrix, builder.CreateConstant(2.0f));

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("matrix takes no division"), std::string::npos);
}

TEST(ProgramIRBuilderTest, DerivesTheBinaryResultType) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto vector3 = builder.CreateConstruct(SLType::Float3, {one, one, one});
  const auto matrix =
      builder.CreateConstruct(SLType::Float3x3, {one, one, one, one, one, one, one, one, one});
  const auto scaled = builder.CreateBinary(IRBinaryOp::Mul, vector3, one);
  const auto transformed = builder.CreateBinary(IRBinaryOp::Mul, matrix, vector3);
  const auto scaledMatrix = builder.CreateBinary(IRBinaryOp::Mul, one, matrix);

  ASSERT_NE(scaled, INVALID_VALUE_ID);
  ASSERT_NE(transformed, INVALID_VALUE_ID);
  ASSERT_NE(scaledMatrix, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[scaled].type, SLType::Float3);
  EXPECT_EQ(builder.IR().values[transformed].type, SLType::Float3);
  EXPECT_EQ(builder.IR().values[scaledMatrix].type, SLType::Float3x3);
  builder.StoreColorOutput(builder.CreateConstruct(
      SLType::Float4,
      {builder.CreateSwizzle(transformed, "x"), builder.CreateSwizzle(transformed, "y"),
       builder.CreateSwizzle(transformed, "z"), builder.CreateSwizzle(scaled, "x")}));
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, FixesTheBuiltinTypeAndStage) {
  ProgramIRBuilder builder = {};
  const auto fragCoord = builder.CreateBuiltin(IRBuiltin::FragCoord);
  ASSERT_NE(fragCoord, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[fragCoord].type, SLType::Float4);
  builder.StoreColorOutput(fragCoord);
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;

  builder.SetStage(ShaderStage::Vertex);
  EXPECT_EQ(builder.CreateBuiltin(IRBuiltin::FragCoord), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAVertexOnlyOperatorInTheFragmentStage) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto matrix =
      builder.CreateConstruct(SLType::Float3x3, {one, one, one, one, one, one, one, one, one});
  const auto position = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto result =
      builder.CreateCall(OperatorID::TransformPosition, {matrix, position, position});

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the vertex stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAFragmentOperatorInTheVertexStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto input = White(&builder);
  const auto result = builder.CreateCall(
      OperatorID::Luma, {input, builder.CreateConstant(0.299f), builder.CreateConstant(0.587f),
                         builder.CreateConstant(0.114f)});

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, SwizzlesAHalfValueToItsFloatVector) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto halfValue = builder.CreateConstruct(SLType::Half2, {zero, zero});
  const auto selected = builder.CreateSwizzle(halfValue, "xy");
  ASSERT_NE(selected, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[selected].type, SLType::Float2);
}

TEST(ProgramIRBuilderTest, IndexesAUniformArrayElement) {
  ProgramIRBuilder builder = {};
  const auto array =
      builder.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  const auto element = builder.Index(array, builder.CreateIntConstant(2));

  ASSERT_NE(element, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[element].type, SLType::Float4);
  const auto* node = builder.IR().NodeOf(element);
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->kind, IRNodeKind::Index);
  builder.StoreColorOutput(element);
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, RejectsAnIndexOutsideTheArray) {
  ProgramIRBuilder builder = {};
  const auto array =
      builder.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  const auto element = builder.Index(array, builder.CreateIntConstant(4));

  EXPECT_EQ(element, INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("outside the uniform array"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnIndexOnANonArray) {
  ProgramIRBuilder builder = {};
  const auto scalar =
      builder.AddUniform({"size", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  const auto result = builder.Index(scalar, builder.CreateIntConstant(0));

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("not a uniform array"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsANonIntegerIndex) {
  ProgramIRBuilder builder = {};
  const auto array =
      builder.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  const auto result = builder.Index(array, builder.CreateConstant(1.0f));

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("must be an int"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsTextureReadWithoutASampler) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto notASampler = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto result = builder.CreateTextureSample(notASampler, notASampler);

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("needs a sampler operand"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnImplicitLodTextureReadInTheVertexStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  const auto one = builder.CreateConstant(1.0f);
  const auto coordinate = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto sample = builder.CreateTextureSample(sampler, coordinate);

  EXPECT_EQ(sample, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnAttributeReadInTheFragmentStage) {
  ProgramIRBuilder builder = {};
  const auto attribute = builder.AddAttribute({"position", SLType::Float2, Precision::High, 0});
  const auto result = builder.CreateSwizzle(attribute, "x");

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("outside the stage that defined it"), std::string::npos);
}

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
// ── Math nodes ────────────────────────────────────────────────────────────────────────────────

TEST(ProgramIRBuilderTest, BuildsEveryMathFormWithTheTypeItsOperandsGive) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto two = builder.CreateConstant(2.0f);
  ASSERT_NE(one, INVALID_VALUE_ID);
  ASSERT_NE(two, INVALID_VALUE_ID);
  for (const auto op :
       {IRMathOp::Negate, IRMathOp::Floor, IRMathOp::Sqrt, IRMathOp::Cos, IRMathOp::Sin}) {
    const auto value = builder.CreateMath(op, {one});
    ASSERT_NE(value, INVALID_VALUE_ID) << "math form " << static_cast<int>(op);
    EXPECT_EQ(builder.IR().values[value].type, SLType::Float);
  }
  const auto arc = builder.CreateMath(IRMathOp::Atan2, {one, two});
  ASSERT_NE(arc, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[arc].type, SLType::Float);

  // A vector operand keeps its type: the node computes it component by component.
  const auto vector = builder.CreateConstruct(SLType::Float2, {one, two});
  ASSERT_NE(vector, INVALID_VALUE_ID);
  const auto floored = builder.CreateMath(IRMathOp::Floor, {vector});
  ASSERT_NE(floored, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[floored].type, SLType::Float2);

  const auto matrix =
      builder.AddUniform({"matrix", SLType::Float4x4, Precision::High, ShaderStage::Fragment, 1});
  ASSERT_NE(matrix, INVALID_VALUE_ID);
  const auto narrowed = builder.CreateMath(IRMathOp::Mat3FromMat4, {matrix});
  ASSERT_NE(narrowed, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[narrowed].type, SLType::Float3x3);

  EXPECT_FALSE(builder.Failed()) << builder.Failure();
}

TEST(ProgramIRBuilderTest, RefusesAMathFormItsOperandsDoNotFit) {
  const auto refuses = [](const std::function<void(ProgramIRBuilder*)>& build) {
    ProgramIRBuilder builder = {};
    builder.SetStage(ShaderStage::Fragment);
    build(&builder);
    EXPECT_TRUE(builder.Failed());
    EXPECT_FALSE(builder.Failure().empty());
  };
  refuses([](ProgramIRBuilder* builder) { builder->CreateMath(IRMathOp::Floor, {}); });
  refuses([](ProgramIRBuilder* builder) {
    const auto one = builder->CreateConstant(1.0f);
    builder->CreateMath(IRMathOp::Atan2, {one});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto one = builder->CreateConstant(1.0f);
    const auto two = builder->CreateConstant(2.0f);
    builder->CreateMath(IRMathOp::Floor, {one, two});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto integer = builder->CreateIntConstant(1);
    builder->CreateMath(IRMathOp::Floor, {integer});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto one = builder->CreateConstant(1.0f);
    const auto two = builder->CreateConstant(2.0f);
    builder->CreateMath(IRMathOp::Atan2, {one, two, one});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto one = builder->CreateConstant(1.0f);
    builder->CreateMath(IRMathOp::Mat3FromMat4, {one});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto matrix = builder->AddUniform(
        {"matrix", SLType::Float3x3, Precision::High, ShaderStage::Fragment, 1});
    builder->CreateMath(IRMathOp::Mat3FromMat4, {matrix});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto matrix = builder->AddUniform(
        {"matrix", SLType::Float4x4, Precision::High, ShaderStage::Fragment, 1});
    builder->CreateMath(IRMathOp::Floor, {matrix});
  });
}

TEST(ProgramIRBuilderTest, BuildsTheIntegerOperationsOnIntScalars) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto three = builder.CreateIntConstant(3);
  const auto two = builder.CreateIntConstant(2);
  ASSERT_NE(three, INVALID_VALUE_ID);
  ASSERT_NE(two, INVALID_VALUE_ID);
  for (const auto op : {IRBinaryOp::Rem, IRBinaryOp::BitAnd, IRBinaryOp::BitOr, IRBinaryOp::BitXor,
                        IRBinaryOp::ShiftLeft, IRBinaryOp::ShiftRight}) {
    const auto value = builder.CreateBinary(op, three, two);
    ASSERT_NE(value, INVALID_VALUE_ID) << "operation " << static_cast<int>(op);
    EXPECT_EQ(builder.IR().values[value].type, SLType::Int);
  }
  EXPECT_FALSE(builder.Failed()) << builder.Failure();
}

TEST(ProgramIRBuilderTest, RefusesTheIntegerOperationsOnAFloat) {
  for (const auto op : {IRBinaryOp::Rem, IRBinaryOp::BitAnd, IRBinaryOp::BitOr, IRBinaryOp::BitXor,
                        IRBinaryOp::ShiftLeft, IRBinaryOp::ShiftRight}) {
    ProgramIRBuilder builder = {};
    builder.SetStage(ShaderStage::Fragment);
    const auto one = builder.CreateConstant(1.0f);
    const auto two = builder.CreateConstant(2.0f);
    EXPECT_EQ(builder.CreateBinary(op, one, two), INVALID_VALUE_ID)
        << "operation " << static_cast<int>(op);
    EXPECT_TRUE(builder.Failed());
  }
}

TEST(ProgramIRBuilderTest, ReadsAMatrixColumnByAConstantIndex) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  std::vector<ValueID> columns = {};
  for (size_t column = 0; column < 4; ++column) {
    columns.push_back(builder.CreateConstruct(SLType::Float4, {one, one, one, one}));
  }
  const auto matrix = builder.CreateConstruct(SLType::Float4x4, columns);
  ASSERT_NE(matrix, INVALID_VALUE_ID);
  const auto second = builder.MatrixColumn(matrix, builder.CreateIntConstant(2));
  ASSERT_NE(second, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[second].type, SLType::Float4);

  // A column of a value in hand has no address to chain through, so a runtime index is refused.
  const auto runtimeIndex = builder.CreateIntConstant(1);
  EXPECT_EQ(builder.MatrixColumn(matrix, builder.CreateIntConstant(4)), INVALID_VALUE_ID);
  EXPECT_EQ(builder.MatrixColumn(columns[0], builder.CreateIntConstant(0)), INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
  EXPECT_FALSE(builder.Failure().empty());
  EXPECT_NE(runtimeIndex, INVALID_VALUE_ID);
}

TEST(ProgramIRBuilderTest, BuildsBoolConstantsComparisonsAndConnectives) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto yes = builder.CreateBoolConstant(true);
  const auto no = builder.CreateBoolConstant(false);
  ASSERT_NE(yes, INVALID_VALUE_ID);
  ASSERT_NE(no, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[yes].type, SLType::Bool);

  const auto less = builder.CreateCompare(IRCompareOp::Less, one, one);
  ASSERT_NE(less, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[less].type, SLType::Bool);

  // A comparison of vectors reads each component, so its result is a bool vector.
  const auto pair = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto pairLess = builder.CreateCompare(IRCompareOp::LessEqual, pair, pair);
  ASSERT_NE(pairLess, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[pairLess].type, SLType::Bool2);

  const auto both = builder.CreateLogical(IRLogicalOp::And, {less, yes});
  const auto either = builder.CreateLogical(IRLogicalOp::Or, {less, no});
  const auto negated = builder.CreateLogical(IRLogicalOp::Not, {less});
  for (const auto value : {both, either, negated}) {
    ASSERT_NE(value, INVALID_VALUE_ID);
    EXPECT_EQ(builder.IR().values[value].type, SLType::Bool);
  }
  // A bool reads as a number and a number as a bool.
  const auto asFloat = builder.CreateConvert(both, SLType::Float);
  const auto asBool = builder.CreateConvert(one, SLType::Bool);
  ASSERT_NE(asFloat, INVALID_VALUE_ID);
  ASSERT_NE(asBool, INVALID_VALUE_ID);
  EXPECT_FALSE(builder.Failed()) << builder.Failure();
}

TEST(ProgramIRBuilderTest, RefusesTheBoolFormsThatDoNotFit) {
  const auto refuses = [](const std::function<void(ProgramIRBuilder*)>& build) {
    ProgramIRBuilder builder = {};
    builder.SetStage(ShaderStage::Fragment);
    build(&builder);
    EXPECT_TRUE(builder.Failed());
    EXPECT_FALSE(builder.Failure().empty());
  };
  refuses([](ProgramIRBuilder* builder) {
    // Booleans order in no language.
    const auto yes = builder->CreateBoolConstant(true);
    builder->CreateCompare(IRCompareOp::Less, yes, yes);
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto one = builder->CreateConstant(1.0f);
    const auto two = builder->CreateIntConstant(2);
    builder->CreateCompare(IRCompareOp::Equal, one, two);
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto one = builder->CreateConstant(1.0f);
    const auto yes = builder->CreateBoolConstant(true);
    builder->CreateLogical(IRLogicalOp::And, {one, yes});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto one = builder->CreateConstant(1.0f);
    const auto pair = builder->CreateConstruct(SLType::Float2, {one, one});
    const auto wide = builder->CreateCompare(IRCompareOp::Less, pair, pair);
    const auto narrow = builder->CreateCompare(IRCompareOp::Less, one, one);
    builder->CreateLogical(IRLogicalOp::Or, {wide, narrow});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto yes = builder->CreateBoolConstant(true);
    builder->CreateLogical(IRLogicalOp::Not, {yes, yes});
  });
  refuses([](ProgramIRBuilder* builder) {
    const auto yes = builder->CreateBoolConstant(true);
    const auto pair = builder->CreateConstruct(SLType::Bool2, {yes, yes});
    builder->CreateConvert(pair, SLType::Float);
  });
}

TEST(ProgramIRBuilderTest, BuildsADerivativeOfAFloatValue) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  for (const auto op : {IRDerivativeOp::Dx, IRDerivativeOp::Dy, IRDerivativeOp::Fwidth}) {
    const auto derived = builder.CreateDerivative(op, one);
    ASSERT_NE(derived, INVALID_VALUE_ID);
    EXPECT_EQ(builder.IR().values[derived].type, SLType::Float);
  }
  const auto matrix = builder.CreateConstruct(
      SLType::Float2x2, {builder.CreateConstruct(SLType::Float2, {one, one}),
                         builder.CreateConstruct(SLType::Float2, {one, one})});
  EXPECT_EQ(builder.CreateDerivative(IRDerivativeOp::Dx, matrix), INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());

  ProgramIRBuilder second = {};
  second.SetStage(ShaderStage::Fragment);
  const auto integer = second.CreateIntConstant(1);
  EXPECT_EQ(second.CreateDerivative(IRDerivativeOp::Dy, integer), INVALID_VALUE_ID);
  EXPECT_TRUE(second.Failed());
}

TEST(ProgramIRBuilderTest, BuildsExplicitLevelAndTexelReads) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto sampler = builder.AddSampler({"tex", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto coordinate = builder.CreateConstruct(
      SLType::Float2, {builder.CreateConstant(0.5f), builder.CreateConstant(0.25f)});
  const auto lod = builder.CreateConstant(1.0f);
  const auto lifted = builder.CreateTextureSampleLod(sampler, coordinate, lod);
  ASSERT_NE(lifted, INVALID_VALUE_ID) << builder.Failure();
  EXPECT_EQ(builder.IR().values[lifted].type, SLType::Float4);

  const auto intCoordinate = builder.CreateConstruct(
      SLType::Int2, {builder.CreateIntConstant(3), builder.CreateIntConstant(4)});
  const auto level = builder.CreateIntConstant(0);
  const auto texel = builder.CreateTextureFetch(sampler, intCoordinate, level);
  ASSERT_NE(texel, INVALID_VALUE_ID) << builder.Failure();
  EXPECT_EQ(builder.IR().values[texel].type, SLType::Float4);

  // A texel read takes an int2 coordinate and an int level; an explicit-level read takes a float
  // level and a sampler.
  ProgramIRBuilder broken = {};
  broken.SetStage(ShaderStage::Fragment);
  const auto brokenSampler = broken.AddSampler({"tex", SLType::Texture2DSampler, 0});
  const auto floatPair = broken.CreateConstruct(
      SLType::Float2, {broken.CreateConstant(0.0f), broken.CreateConstant(0.0f)});
  EXPECT_EQ(broken.CreateTextureFetch(brokenSampler, floatPair, broken.CreateIntConstant(0)),
            INVALID_VALUE_ID);
  EXPECT_TRUE(broken.Failed());
  ProgramIRBuilder second = {};
  second.SetStage(ShaderStage::Fragment);
  const auto secondSampler = second.AddSampler({"tex", SLType::Texture2DSampler, 0});
  EXPECT_EQ(second.CreateTextureSampleLod(secondSampler, floatPair, second.CreateIntConstant(1)),
            INVALID_VALUE_ID);
  EXPECT_TRUE(second.Failed());
}

// pow, smoothstep and mix are math forms over a float value, with a scalar allowed beside a
// vector for the edges and the weight.
TEST(ProgramIRBuilderTest, BuildsPowSmoothStepAndMixAsMath) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto pair = builder.CreateConstruct(SLType::Float2, {one, one});
  for (const auto value : {builder.CreateMath(IRMathOp::Pow, {pair, pair}),
                           builder.CreateMath(IRMathOp::SmoothStep, {one, pair, pair}),
                           builder.CreateMath(IRMathOp::Mix, {pair, pair, one}),
                           builder.CreateMath(IRMathOp::Pow, {one, one})}) {
    ASSERT_NE(value, INVALID_VALUE_ID) << builder.Failure();
  }
  ProgramIRBuilder broken = {};
  broken.SetStage(ShaderStage::Fragment);
  const auto integer = broken.CreateIntConstant(1);
  EXPECT_EQ(broken.CreateMath(IRMathOp::Pow, {integer, integer}), INVALID_VALUE_ID);
  EXPECT_TRUE(broken.Failed());
  ProgramIRBuilder second = {};
  second.SetStage(ShaderStage::Fragment);
  const auto scalar = second.CreateConstant(1.0f);
  const auto vector = second.CreateConstruct(SLType::Float2, {scalar, scalar});
  EXPECT_EQ(second.CreateMath(IRMathOp::Mix, {scalar, vector, scalar}), INVALID_VALUE_ID);
  EXPECT_TRUE(second.Failed());
}

}  // namespace tgfx
