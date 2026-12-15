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

TEST(ProgramIRBuilderTest, BuildsTypedCallAndStore) {
  ProgramIRBuilder builder = {};
  const auto input =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "inputColor");
  const auto kr = builder.CreateConstant(0.299f);
  const auto kg = builder.CreateConstant(0.587f);
  const auto kb = builder.CreateConstant(0.114f);
  ASSERT_NE(input, INVALID_VALUE_ID);
  ASSERT_NE(kr, INVALID_VALUE_ID);
  ASSERT_NE(kg, INVALID_VALUE_ID);
  ASSERT_NE(kb, INVALID_VALUE_ID);

  const auto result = builder.CreateCall(OperatorID::Luma, {input, kr, kg, kb});
  ASSERT_NE(result, INVALID_VALUE_ID);
  builder.MarkStageRole(input, IRStageRole::FragmentOutput);
  builder.StoreOutput(input, result);

  std::string error;
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  ASSERT_EQ(builder.IR().values.size(), 6u);
  ASSERT_EQ(builder.IR().exprs.size(), 4u);
  // The call is anchored: one statement reads the call into a local, and the output stores it.
  ASSERT_EQ(builder.IR().fragmentStatements.size(), 2u);
  const auto& call = builder.IR().exprs.back();
  EXPECT_TRUE(std::holds_alternative<CallData>(call.data));
  ASSERT_NE(ExprData<CallData>(call), nullptr);
  EXPECT_EQ(ExprData<CallData>(call)->op, OperatorID::Luma);
  const auto callArgs = ExprArgs(builder.IR(), call);
  EXPECT_EQ(callArgs.size(), 4u);
  EXPECT_EQ(std::vector<ValueID>(callArgs.begin(), callArgs.end()),
            (std::vector<ValueID>{input, kr, kg, kb}));
  EXPECT_EQ(builder.IR().fragmentStatements[0].kind, IRStatementKind::Assign);
  EXPECT_EQ(builder.IR().fragmentStatements[0].dst.base, result);
  EXPECT_EQ(builder.IR().fragmentStatements[1].kind, IRStatementKind::StoreOutput);
  EXPECT_EQ(builder.IR().fragmentStatements[1].src, result);
}

TEST(ProgramIRBuilderTest, ReadsALocalAtThePointTheReadWasWritten) {
  // A read is one statement at its own position: the value it returns keeps what the slot carried
  // there, so a later write does not reach back into it. This is what makes a shader's arithmetic
  // readable without knowing how either backend schedules evaluation.
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto white =
      Value<Float4>::Make(&builder, builder.CreateConstruct(SLType::Float4, {one, one, one, one}));
  ASSERT_TRUE(white.valid());
  Local<Float4> slot(&builder, "slot");
  slot.assign(white);
  const auto before = slot.read();
  const auto five = builder.CreateConstant(5.0f);
  const auto gray = Value<Float4>::Make(
      &builder, builder.CreateConstruct(SLType::Float4, {five, five, five, five}));
  ASSERT_TRUE(gray.valid());
  slot.assign(gray);
  const auto after = slot.read();
  ASSERT_TRUE(before.valid());
  ASSERT_TRUE(after.valid());

  EXPECT_NE(ValueAccess::Id(before), ValueAccess::Id(after));
  const auto& statements = builder.IR().fragmentStatements;
  ASSERT_EQ(statements.size(), 4u);
  EXPECT_EQ(statements[0].src, ValueAccess::Id(white));
  EXPECT_EQ(statements[1].dst.base, ValueAccess::Id(before));
  EXPECT_EQ(statements[1].src, ValueAccess::Id(slot.handle()));
  EXPECT_EQ(statements[2].src, ValueAccess::Id(gray));
  EXPECT_EQ(statements[3].dst.base, ValueAccess::Id(after));
  EXPECT_EQ(statements[3].src, ValueAccess::Id(slot.handle()));
}

TEST(ProgramIRBuilderTest, KeepsFloatConstantsAsBits) {
  ProgramIRBuilder builder = {};
  const auto value = builder.CreateConstant(0.1f);
  ASSERT_NE(value, INVALID_VALUE_ID);
  ASSERT_EQ(builder.IR().exprs.size(), 1u);
  ASSERT_NE(ExprData<FloatConstantData>(builder.IR().exprs[0]), nullptr);
  EXPECT_EQ(ExprData<FloatConstantData>(builder.IR().exprs[0])->bits, FloatBits(0.1f));
}

TEST(ProgramIRBuilderTest, RecordsFieldAssignment) {
  ProgramIRBuilder builder = {};
  const auto yuv = builder.CreateValue(SLType::Float3, Precision::High, IRValueKind::Local, "yuv");
  const auto sampler =
      builder.CreateValue(SLType::Texture2DSampler, Precision::Default, IRValueKind::Sampler);
  const auto coord = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local);
  const auto sample = builder.CreateTextureSample(sampler, coord, "tgfxRead0");
  // The read is anchored: the returned value is a local whose one statement reads the named
  // sample expression, so the name belongs to that expression.
  EXPECT_EQ(builder.IR().values[sample].kind, IRValueKind::Local);
  const auto* sampleData = ExprData<SampleData>(builder.IR().exprs.back());
  ASSERT_NE(sampleData, nullptr);
  EXPECT_EQ(sampleData->samplerType, SLType::Texture2DSampler);
  const auto red = builder.CreateSwizzle(sample, "r");
  builder.Assign({yuv, SwizzleMask::X()}, red);
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sample);

  std::string error;
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  ASSERT_EQ(builder.IR().fragmentStatements.size(), 3u);
  EXPECT_EQ(builder.IR().fragmentStatements[1].dst.base, yuv);
  EXPECT_EQ(builder.IR().fragmentStatements[1].dst.swizzle.count, 1u);
  EXPECT_EQ(builder.IR().fragmentStatements[1].dst.swizzle.components[0], 0u);
}

TEST(ProgramIRBuilderTest, InternsInterfaceResources) {
  ProgramIRBuilder builder = {};
  const auto attributeValue =
      builder.InternValue("position", SLType::Float2, Precision::High, IRValueKind::Attribute);
  const auto attributeId = builder.AddAttribute({"position", SLType::Float2, Precision::High, 0});
  EXPECT_EQ(attributeId, attributeValue);
  EXPECT_EQ(builder.Interface().attributes.size(), 1u);

  const auto uniformValue =
      builder.InternValue("color", SLType::Float4, Precision::High, IRValueKind::Uniform);
  const auto uniformId =
      builder.AddUniform({"color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  EXPECT_EQ(uniformId, uniformValue);
  EXPECT_EQ(builder.Interface().uniforms.size(), 1u);

  const auto samplerId = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  ASSERT_NE(samplerId, INVALID_VALUE_ID);
  EXPECT_EQ(builder.Interface().samplers.size(), 1u);

  const auto varyingId = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  ASSERT_NE(varyingId, INVALID_VALUE_ID);
  EXPECT_EQ(builder.Interface().varyings.size(), 1u);
  EXPECT_EQ(builder.Interface().attributes[0].location, 0u);
  EXPECT_EQ(builder.Interface().varyings[0].location, 0u);
  EXPECT_EQ(builder.Interface().samplers[0].binding, 0u);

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
  EXPECT_EQ(uniforms[3].size, 12u);
  EXPECT_EQ(uniforms[4].offset, 64u);
  EXPECT_EQ(uniforms[4].arrayStride, 16u);
  EXPECT_EQ(uniforms[4].size, 32u);
  ASSERT_EQ(builder.Interface().uniformBlocks.size(), 1u);
  EXPECT_EQ(builder.Interface().uniformBlocks[0].size, 96u);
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

TEST(ProgramIRBuilderTest, RecordsBuiltinReads) {
  ProgramIRBuilder builder = {};
  const auto fragCoord = builder.CreateBuiltin(IRBuiltin::FragCoord);
  ASSERT_NE(fragCoord, INVALID_VALUE_ID);
  ASSERT_EQ(builder.IR().exprs.size(), 1u);
  EXPECT_TRUE(std::holds_alternative<BuiltinData>(builder.IR().exprs[0].data));
  ASSERT_NE(ExprData<BuiltinData>(builder.IR().exprs[0]), nullptr);
  EXPECT_EQ(ExprData<BuiltinData>(builder.IR().exprs[0])->builtin, IRBuiltin::FragCoord);
  EXPECT_EQ(builder.IR().values[fragCoord].debugName, "gl_FragCoord");

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, RecordsDeviceSpaceRead) {
  ProgramIRBuilder builder = {};
  const auto matrix =
      builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Uniform, "matrix");
  const auto fragCoord = builder.CreateBuiltin(IRBuiltin::FragCoord);
  const auto xy = builder.CreateSwizzle(fragCoord, "xy");
  const auto coord = builder.CreateCall(OperatorID::DeviceCoord, {matrix, xy}, "deviceCoord");
  const auto sampler =
      builder.CreateValue(SLType::Texture2DSampler, Precision::Default, IRValueKind::Sampler);
  const auto read = builder.CreateTextureSample(sampler, coord, "deviceRead");
  const auto input =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "inputColor");
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  const auto result = builder.CreateCall(OperatorID::MulAlpha, {read, input}, "outputColor");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, result);

  std::string error;
  ASSERT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  // Every creator anchored its result: the coordinate call, the sample and the blend each add a
  // statement that reads the expression into a local.
  ASSERT_EQ(builder.IR().fragmentStatements.size(), 4u);
  EXPECT_TRUE(std::holds_alternative<CallData>(builder.IR().exprs.back().data));
  EXPECT_EQ(ExprData<CallData>(builder.IR().exprs.back())->op, OperatorID::MulAlpha);
  bool foundCoord = false;
  bool foundRead = false;
  for (const auto& value : builder.IR().values) {
    foundCoord = foundCoord || value.debugName == "deviceCoord";
    foundRead = foundRead || value.debugName == "deviceRead";
  }
  EXPECT_TRUE(foundCoord);
  EXPECT_TRUE(foundRead);
}

TEST(ProgramIRBuilderTest, RejectsAComponentStoreThatWritesOneComponentTwice) {
  ProgramIRBuilder builder = {};
  const auto target =
      builder.CreateValue(SLType::Float3, Precision::High, IRValueKind::Local, "target");
  const auto source =
      builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "source");
  SwizzleMask duplicate = {};
  ASSERT_TRUE(ParseSwizzleMask("yy", &duplicate));
  builder.Assign({target, duplicate}, source);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("writes one component twice"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAComponentStoreToAVarying) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0});
  const auto zero = builder.CreateConstant(0.0f);
  const auto pair = builder.CreateConstruct(SLType::Float2, {zero, zero});
  SwizzleMask xy = {};
  ASSERT_TRUE(ParseSwizzleMask("xy", &xy));
  builder.StoreVarying({varying, xy}, pair);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("cannot write a component selection"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsABreakOutsideEveryLoop) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  builder.CreateBreakWhen(zero);
  EXPECT_TRUE(builder.Failed());
}

TEST(ProgramIRBuilderTest, RejectsANonScalarBreakTest) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  const auto start = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  {
    ProgramIRBuilder::ForScope loop(&builder, start, bound, step, "index");
    builder.CreateBreakWhen(zero4);
  }
  EXPECT_TRUE(builder.Failed());
}

TEST(ProgramIRBuilderTest, ReadsDestinationColorFollowsTheRole) {
  ProgramIRBuilder builder = {};
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  const auto dst =
      builder.InternValue("tgx_FragColor", SLType::Float4, Precision::High, IRValueKind::Local);
  const auto plain = builder.CreateConstant(1.0f);
  // A program that never touches the destination color reads it as false.
  EXPECT_FALSE(ReadsDestinationColor(builder.IR()));
  // The read counts through a call argument and through an assignment source alike.
  builder.MarkStageRole(dst, IRStageRole::DestinationColor);
  const auto read =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "dstRead");
  builder.Assign({read}, dst);
  builder.StoreOutput(output, read);
  EXPECT_TRUE(ReadsDestinationColor(builder.IR()));
  // Values without the role, even when read, keep the answer false.
  ProgramIRBuilder other = {};
  const auto otherOut =
      other.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  other.StoreOutput(otherOut, other.CreateConstant(1.0f));
  other.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "plain");
  EXPECT_FALSE(ReadsDestinationColor(other.IR()));
  (void)plain;
}

TEST(ProgramIRBuilderTest, RejectsBinaryOperandShapeMismatch) {
  ProgramIRBuilder builder = {};
  const auto left = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local);
  const auto right = builder.CreateValue(SLType::Float3, Precision::High, IRValueKind::Local);
  const auto result = builder.CreateBinary(IRBinaryOp::Add, left, right);

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("operand 1"), std::string::npos);
  EXPECT_TRUE(builder.IR().exprs.empty());
}

TEST(ProgramIRBuilderTest, RejectsBinaryMixOfIntegerAndFloat) {
  ProgramIRBuilder builder = {};
  const auto integer = builder.CreateIntConstant(1);
  const auto number = builder.CreateConstant(1.0f);
  const auto result = builder.CreateBinary(IRBinaryOp::Add, integer, number);

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("mixes an integer"), std::string::npos);
}

TEST(ProgramIRBuilderTest, DerivesTheSwizzleWidthFromItsMask) {
  ProgramIRBuilder builder = {};
  const auto source = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local);
  const auto rgb = builder.CreateSwizzle(source, "xyz");

  ASSERT_NE(rgb, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[rgb].type, SLType::Float3);
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, RejectsAnOverlongSwizzle) {
  ProgramIRBuilder builder = {};
  const auto source = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local);
  const auto result = builder.CreateSwizzle(source, "xyzwx");

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("one to four components"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsSwizzleOfAMatrix) {
  ProgramIRBuilder builder = {};
  const auto matrix = builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local);
  const auto result = builder.CreateSwizzle(matrix, "x");

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("scalar or vector operand"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsIncompleteConstruct) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto two = builder.CreateConstant(2.0f);
  const auto result = builder.CreateConstruct(SLType::Float4, {one, two});

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("operands supply 2"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsVertexTargetInFragmentStatement) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto vertexLocal =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "position");
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto splat = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.Assign({vertexLocal}, splat);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("reads the value 'position'"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsVertexReadOfFragmentValue) {
  ProgramIRBuilder builder = {};
  const auto fragmentLocal =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "color");
  builder.SetStage(ShaderStage::Vertex);
  const auto vertexLocal =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "position");
  builder.Assign({vertexLocal}, fragmentLocal);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("reads the value 'color'"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsCrossStageExpressionArgument) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto edge =
      builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "edge");
  builder.SetStage(ShaderStage::Fragment);
  builder.CreateSwizzle(edge, "xy");

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("reads the value 'edge'"), std::string::npos);
}

TEST(ProgramIRBuilderTest, KeepsTheFirstFailure) {
  ProgramIRBuilder builder = {};
  builder.MarkFailed("the first failure");
  builder.MarkFailed("the second failure");
  EXPECT_EQ(builder.Failure(), "the first failure");
}

TEST(ProgramIRBuilderTest, RejectsAssignmentFamilyMismatch) {
  ProgramIRBuilder builder = {};
  const auto target = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local);
  const auto integer = builder.CreateIntConstant(3);
  builder.Assign({target}, integer);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("mixes an integer"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsSwizzledAssignmentOutsideTheBase) {
  ProgramIRBuilder builder = {};
  const auto target = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local);
  const auto source = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local);
  builder.Assign({target, SwizzleMask::XYZ()}, source);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("a component the operand does not have"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsLoopHeaderFromTheOtherStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto init = builder.CreateValue(SLType::Int, Precision::High, IRValueKind::Local, "start");
  builder.SetStage(ShaderStage::Fragment);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  { ProgramIRBuilder::ForScope loop(&builder, init, bound, step, "index"); }

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("reads the value 'start'"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsTextureReadWithoutASampler) {
  ProgramIRBuilder builder = {};
  const auto notASampler = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local);
  const auto coordinate = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local);
  const auto result = builder.CreateTextureSample(notASampler, coordinate);

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("needs a sampler operand"), std::string::npos);
  EXPECT_TRUE(builder.IR().exprs.empty());
}

TEST(ProgramIRBuilderTest, DerivesTheBinaryResultType) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto vector3 = builder.CreateValue(SLType::Float3, Precision::High, IRValueKind::Local);
  const auto matrix = builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local);
  const auto scaled = builder.CreateBinary(IRBinaryOp::Mul, vector3, one);
  const auto transformed = builder.CreateBinary(IRBinaryOp::Mul, matrix, vector3);

  ASSERT_NE(scaled, INVALID_VALUE_ID);
  ASSERT_NE(transformed, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[scaled].type, SLType::Float3);
  EXPECT_EQ(builder.IR().values[transformed].type, SLType::Float3);
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, FixesTheBuiltinTypeAndStage) {
  ProgramIRBuilder builder = {};
  const auto fragCoord = builder.CreateBuiltin(IRBuiltin::FragCoord);
  ASSERT_NE(fragCoord, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[fragCoord].type, SLType::Float4);
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;

  builder.SetStage(ShaderStage::Vertex);
  EXPECT_EQ(builder.CreateBuiltin(IRBuiltin::FragCoord), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, DerivesTheSamplerTypeFromTheSamplerValue) {
  ProgramIRBuilder builder = {};
  const auto sampler = builder.AddSampler({"dst", SLType::Texture2DRectSampler, 0});
  const auto coordinate = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local);
  const auto sample = builder.CreateTextureSample(sampler, coordinate);

  ASSERT_NE(sample, INVALID_VALUE_ID);
  const auto* data = ExprData<SampleData>(builder.IR().exprs.back());
  ASSERT_NE(data, nullptr);
  EXPECT_EQ(data->samplerType, SLType::Texture2DRectSampler);
  EXPECT_EQ(builder.IR().values[sample].type, SLType::Float4);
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

TEST(ProgramIRBuilderTest, IndexesAUniformArrayElement) {
  ProgramIRBuilder builder = {};
  const auto array =
      builder.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  const auto element = builder.Index(array, builder.CreateIntConstant(2));

  ASSERT_NE(element, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[element].type, SLType::Float4);
  ASSERT_NE(ExprData<IndexData>(builder.IR().exprs.back()), nullptr);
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

TEST(ProgramIRBuilderTest, RejectsCounterUseAfterTheLoop) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  ValueID counter = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope loop(&builder, zero, bound, step, "index");
    counter = loop.counter();
  }
  ASSERT_NE(counter, INVALID_VALUE_ID);

  const auto converted = builder.CreateConvert(counter, SLType::Float);
  EXPECT_EQ(converted, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("outside the block that owns it"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsALoopBodyValueUsedAfterTheLoop) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  ValueID tap = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::ForScope loop(&builder, zero, bound, step, "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    tap = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "tap");
  }
  const auto one = builder.CreateConstant(1.0f);
  const auto statementsBefore = builder.IR().fragmentStatements.size();
  builder.Assign({tap}, one);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("outside the block that owns it"), std::string::npos);
  EXPECT_EQ(builder.IR().fragmentStatements.size(), statementsBefore);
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
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, color);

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
  EXPECT_NE(builder.Failure().find("outside the block that owns it"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsANonIntegerLoopBound) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateConstant(4.0f);
  const auto step = builder.CreateIntConstant(1);
  ProgramIRBuilder::ForScope loop(&builder, zero, bound, step, "index");

  EXPECT_EQ(loop.counter(), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("integer bound"), std::string::npos);
  EXPECT_TRUE(builder.IR().fragmentStatements.empty());
}

TEST(ProgramIRBuilderTest, DerivesTheStoreKindFromTheRole) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  const auto local =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "tap");
  builder.StoreOutput(local, color);
  ASSERT_EQ(builder.IR().fragmentStatements.size(), 1u);
  EXPECT_EQ(builder.IR().fragmentStatements[0].kind, IRStatementKind::Assign);

  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, color);
  ASSERT_EQ(builder.IR().fragmentStatements.size(), 2u);
  EXPECT_EQ(builder.IR().fragmentStatements[1].kind, IRStatementKind::StoreOutput);
}

TEST(ProgramIRBuilderTest, RejectsAFragmentProgramWithoutAColorOutput) {
  ProgramIRBuilder builder = {};
  const auto local =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "tap");
  const auto one = builder.CreateConstant(1.0f);
  const auto value = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.Assign({local}, value);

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
  const auto one = builder.CreateConstant(1.0f);
  const auto value = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, value);

  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("aPosition"), std::string::npos) << error;
}

TEST(ProgramIRBuilderTest, AcceptsAStencilPlaceholderOutput) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto value = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, value);

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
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

TEST(ProgramIRBuilderTest, RejectsANameThatBelongsToAnotherKind) {
  ProgramIRBuilder builder = {};
  const auto local =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "shared");
  ASSERT_NE(local, INVALID_VALUE_ID);
  const auto uniform =
      builder.InternValue("shared", SLType::Float4, Precision::High, IRValueKind::Uniform);

  EXPECT_EQ(uniform, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("another kind"), std::string::npos);
}

TEST(ProgramIRBuilderTest, KeepsTheDeclaredAttributePrecision) {
  ProgramIRBuilder builder = {};
  const auto id = builder.AddAttribute({"position", SLType::Float2, Precision::Medium, 0});
  ASSERT_NE(id, INVALID_VALUE_ID);

  EXPECT_EQ(builder.Interface().attributes[0].precision, Precision::Medium);
  EXPECT_EQ(builder.IR().values[id].precision, Precision::Medium);
}

TEST(ProgramIRBuilderTest, ReportsAMissingEmitterValue) {
  ProgramIRBuilder builder = {};
  builder.ReportMissing("input value");

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("missing its input value"), std::string::npos);
}

// The validator is the last line between a malformed emission and a shader that draws wrong or not
// at all, so each rule below has a case that must be rejected. The builder rejects most of them
// while recording; these tests read the validator's own messages, which fire on a tree the builder
// could not produce.
TEST(ProgramIRBuilderTest, RejectsAnAssignmentOfAnotherWidth) {
  ProgramIRBuilder builder = {};
  const auto local =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "value");
  const auto one = builder.CreateConstant(1.0f);
  const auto pair = builder.CreateConstruct(SLType::Float2, {one, one});
  ASSERT_NE(local, INVALID_VALUE_ID);
  ASSERT_NE(pair, INVALID_VALUE_ID);

  builder.Assign({local}, pair);
  EXPECT_NE(builder.Failure().find("components into"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnOutputStoreOfAnotherType) {
  ProgramIRBuilder builder = {};
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "output");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  const auto one = builder.CreateConstant(1.0f);
  const auto rgb = builder.CreateConstruct(SLType::Float3, {one, one, one});
  ASSERT_NE(rgb, INVALID_VALUE_ID);
  builder.StoreOutput(output, rgb);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("writes a value of another type"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAVaryingStoreThatTargetsALocal) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto local =
      builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "local");
  const auto one = builder.CreateConstant(1.0f);
  const auto pair = builder.CreateConstruct(SLType::Float2, {one, one});
  ASSERT_NE(local, INVALID_VALUE_ID);
  builder.StoreVarying({local}, pair);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("not a varying"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsADiscardInTheVertexStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto one = builder.CreateConstant(1.0f);
  const auto condition = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  ASSERT_NE(condition, INVALID_VALUE_ID);
  builder.CreateDiscard(condition);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsADiscardWithANarrowCondition) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto condition = builder.CreateConstruct(SLType::Float2, {one, one});
  ASSERT_NE(condition, INVALID_VALUE_ID);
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
  const auto column =
      builder.CreateValue(SLType::Float3, Precision::High, IRValueKind::Local, "column");
  const auto matrix = builder.CreateConstruct(SLType::Float3x3, {one, column, column});

  EXPECT_EQ(matrix, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("columns or one scalar per component"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsMatrixDivision) {
  ProgramIRBuilder builder = {};
  const auto matrix =
      builder.CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local, "matrix");
  const auto result = builder.CreateBinary(IRBinaryOp::Div, matrix, builder.CreateConstant(2.0f));

  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("matrix takes no division"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnImplicitLodTextureReadInTheVertexStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto sampler = builder.AddSampler({"sampler", SLType::Texture2DSampler, 0});
  const auto coordinate =
      builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "coordinate");
  const auto sample = builder.CreateTextureSample(sampler, coordinate);

  EXPECT_EQ(sample, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, SwizzlesAHalfValueToItsFloatVector) {
  ProgramIRBuilder builder = {};
  const auto halfValue =
      builder.InternValue("halfValue", SLType::Half2, Precision::High, IRValueKind::Local);
  ASSERT_NE(halfValue, INVALID_VALUE_ID);
  const auto selected = builder.CreateSwizzle(halfValue, "xy");
  ASSERT_NE(selected, INVALID_VALUE_ID);
  EXPECT_EQ(builder.IR().values[selected].type, SLType::Float2);
}

TEST(ProgramIRBuilderTest, RejectsAStageSwitchInsideALoop) {
  // A loop lives in one stage's list, so a switch inside its body would leave the begin and the end
  // in different lists. The builder refuses the switch instead of policing the pairing later.
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto start = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  {
    ProgramIRBuilder::ForScope loop(&builder, start, bound, step, "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.SetStage(ShaderStage::Fragment);
    EXPECT_TRUE(builder.Failed());
  }
  EXPECT_NE(builder.Failure().find("cannot change inside a loop or a branch"), std::string::npos);
  // The loop opened in the vertex list and the refused switch left it there.
  ASSERT_EQ(builder.IR().vertexStatements.size(), 1u);
  EXPECT_EQ(builder.IR().vertexStatements[0].kind, IRStatementKind::ForLoopBegin);
  EXPECT_TRUE(builder.IR().fragmentStatements.empty());
}

TEST(ProgramIRBuilderTest, RejectsAValueCreatedInsideABranchAndReadAfterIt) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto err = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "err");
  builder.Assign({err}, zero);
  ValueID inner = INVALID_VALUE_ID;
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, err, zero);
    ASSERT_TRUE(branch.opened());
    inner = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "inner");
  }
  builder.CreateBinary(IRBinaryOp::Add, inner, zero);
  EXPECT_NE(builder.Failure().find("outside the block that owns it"), std::string::npos);
}

// A value created before the branch may be assigned inside it and read after it: that is how a
// branch produces a result.
TEST(ProgramIRBuilderTest, AllowsAssigningAnOuterValueInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  const auto err = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "err");
  builder.Assign({err}, one);
  const auto color =
      builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "color");
  builder.Assign({color}, one);
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, err, zero);
    ASSERT_TRUE(branch.opened());
    builder.Assign({color}, zero);
  }
  const auto doubled = builder.CreateBinary(IRBinaryOp::Add, color, color);
  ASSERT_NE(doubled, INVALID_VALUE_ID);
  EXPECT_FALSE(builder.Failed());
}

// The test compares two values of one type; a scalar against a vector has no spelling.
TEST(ProgramIRBuilderTest, RejectsABranchTestOnTwoTypes) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, zero4, zero);
  EXPECT_FALSE(branch.opened());
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("one type"), std::string::npos);
}

// A branch cannot span the two stage lists, for the reason a loop cannot.
TEST(ProgramIRBuilderTest, RejectsAStageSwitchInsideABranch) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto err = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "err");
  builder.Assign({err}, zero);
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, err, zero);
    ASSERT_TRUE(branch.opened());
    builder.SetStage(ShaderStage::Vertex);
    EXPECT_TRUE(builder.Failed());
  }
  EXPECT_NE(builder.Failure().find("cannot change inside a loop or a branch"), std::string::npos);
}

// A break leaves a loop, so a branch inside a loop is a legal place for one and a branch on its
// own is not.
TEST(ProgramIRBuilderTest, ABreakInsideABranchNeedsALoopAroundIt) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto start = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(4);
  const auto step = builder.CreateIntConstant(1);
  {
    ProgramIRBuilder::ForScope loop(&builder, start, bound, step, "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, zero, zero);
    ASSERT_TRUE(branch.opened());
    builder.CreateBreakWhen(zero);
  }
  EXPECT_FALSE(builder.Failed());

  // A value belongs to the builder that created it, so the second builder makes its own.
  ProgramIRBuilder bare = {};
  const auto bareZero = bare.CreateConstant(0.0f);
  ProgramIRBuilder::IfScope branch(&bare, IRConditionOp::NotEqual, bareZero, bareZero);
  ASSERT_TRUE(branch.opened());
  bare.CreateBreakWhen(bareZero);
  EXPECT_TRUE(bare.Failed());
  EXPECT_NE(bare.Failure().find("no open loop"), std::string::npos) << bare.Failure();
}

// A loop and a branch may nest but never cross. The builder cannot produce the crossing, so the
// validator is checked on a program edited by hand.
TEST(ProgramIRBuilderTest, RejectsACrossedLoopAndBranch) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto err = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "err");
  builder.Assign({err}, zero);
  {
    ProgramIRBuilder::IfScope branch(&builder, IRConditionOp::NotEqual, err, zero);
    ASSERT_TRUE(branch.opened());
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(1), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
  }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  ASSERT_FALSE(builder.Failed());

  // The builder hands out its IR read-only and the IR cannot be copied, so the edited program is
  // the builder's own; the object behind the reference is not const.
  auto& ir = const_cast<ProgramIR&>(builder.IR());
  std::string error = {};
  ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;

  auto& statements = ir.fragmentStatements;
  const auto kindIs = [](IRStatementKind kind) {
    return [kind](const IRStatement& s) { return s.kind == kind; };
  };
  const auto loopEnd =
      std::find_if(statements.begin(), statements.end(), kindIs(IRStatementKind::ForLoopEnd));
  const auto ifEnd =
      std::find_if(statements.begin(), statements.end(), kindIs(IRStatementKind::IfEnd));
  ASSERT_NE(loopEnd, statements.end());
  ASSERT_NE(ifEnd, statements.end());
  ASSERT_LT(loopEnd, ifEnd);
  std::iter_swap(loopEnd, ifEnd);
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  EXPECT_NE(error.find("no matching begin"), std::string::npos) << error;
}

// A branch left open at the end of a stage is rejected, as an open loop is.
TEST(ProgramIRBuilderTest, RejectsABranchWithoutAnEnd) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto err = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "err");
  builder.Assign({err}, zero);
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  // The builder hands out its IR read-only and the IR cannot be copied, so the edited program is
  // the builder's own; the object behind the reference is not const.
  auto& ir = const_cast<ProgramIR&>(builder.IR());
  IRStatement open = {};
  open.kind = IRStatementKind::IfBegin;
  open.condOp = IRConditionOp::NotEqual;
  open.src = err;
  open.condRight = zero;
  ir.fragmentStatements.insert(ir.fragmentStatements.begin(), open);
  std::string error = {};
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  EXPECT_NE(error.find("no matching end"), std::string::npos) << error;
}

TEST(ProgramIRBuilderTest, RejectsAVaryingStoreFromTheFragmentStage) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Vertex);
  const auto varying = builder.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  ASSERT_NE(varying, INVALID_VALUE_ID);
  ASSERT_NE(color, INVALID_VALUE_ID);
  builder.SetStage(ShaderStage::Fragment);
  builder.StoreVarying({varying}, color);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("only written from the vertex stage"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnAssignmentToTheDestinationColor) {
  ProgramIRBuilder builder = {};
  const auto destination =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "destination");
  ASSERT_NE(destination, INVALID_VALUE_ID);
  builder.MarkStageRole(destination, IRStageRole::DestinationColor);
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  ASSERT_NE(color, INVALID_VALUE_ID);
  builder.Assign({destination}, color);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("cannot write a stage output"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnAssignmentToAUniform) {
  ProgramIRBuilder builder = {};
  const auto uniform =
      builder.AddUniform({"size", SLType::Float4, Precision::Default, ShaderStage::Fragment, 1});
  ASSERT_NE(uniform, INVALID_VALUE_ID);
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  ASSERT_NE(color, INVALID_VALUE_ID);
  builder.Assign({uniform}, color);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("not a local"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAStoreIntoTheDestinationColor) {
  ProgramIRBuilder builder = {};
  const auto destination =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "destination");
  ASSERT_NE(destination, INVALID_VALUE_ID);
  builder.MarkStageRole(destination, IRStageRole::DestinationColor);
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  ASSERT_NE(color, INVALID_VALUE_ID);
  builder.StoreOutput(destination, color);

  EXPECT_TRUE(builder.Failed());
  // The plain assign path must not swallow the write the role forbids.
  EXPECT_NE(builder.Failure().find("read only"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAnAttributeReadInTheFragmentStage) {
  ProgramIRBuilder builder = {};
  const auto attribute = builder.AddAttribute({"inPosition", SLType::Float2, Precision::High, 0});
  ASSERT_NE(attribute, INVALID_VALUE_ID);
  builder.SetStage(ShaderStage::Fragment);
  const auto coordinate = builder.CreateSwizzle(attribute, "xy");
  EXPECT_EQ(coordinate, INVALID_VALUE_ID);

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("reads the value 'inPosition'"), std::string::npos);
}

TEST(ProgramIRBuilderTest, RejectsAVertexOnlyOperatorInTheFragmentStage) {
  ProgramIRBuilder builder = {};
  const auto one = builder.CreateConstant(1.0f);
  const auto matrix =
      builder.CreateConstruct(SLType::Float3x3, {one, one, one, one, one, one, one, one, one});
  const auto position = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto offset = builder.CreateConstruct(SLType::Float2, {one, one});
  ASSERT_NE(matrix, INVALID_VALUE_ID);

  const auto result = builder.CreateCall(OperatorID::TransformPosition, {matrix, position, offset});
  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the vertex stage"), std::string::npos);
}

// A fragment-stage operator called from the vertex stage names a function the vertex shell does
// not carry, so the builder refuses the call instead of emitting a broken shader.
TEST(ProgramIRBuilderTest, RejectsAFragmentOperatorInTheVertexStage) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  ASSERT_NE(color, INVALID_VALUE_ID);
  builder.SetStage(ShaderStage::Vertex);
  const auto result = builder.CreateCall(OperatorID::Luma, {color, zero, zero, zero});
  EXPECT_EQ(result, INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("belongs to the fragment stage"), std::string::npos)
      << builder.Failure();
}

TEST(ProgramIRBuilderTest, RejectsALoopHeaderThatReadsABodyWrittenValue) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto intZero = builder.CreateIntConstant(0);
  const auto intOne = builder.CreateIntConstant(1);
  const auto count = builder.CreateValue(SLType::Int, Precision::High, IRValueKind::Local, "count");
  ASSERT_NE(count, INVALID_VALUE_ID);
  const auto bound = builder.CreateBinary(IRBinaryOp::Add, count, intOne);
  ASSERT_NE(bound, INVALID_VALUE_ID);
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  {
    ProgramIRBuilder::ForScope loop(&builder, intZero, bound, intOne, "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.Assign({count}, intOne);
  }
  const auto one = builder.CreateConstant(1.0f);
  const auto white = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.StoreOutput(output, white);

  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("the loop body writes"), std::string::npos) << error;
}

TEST(ProgramIRBuilderTest, AcceptsALoopHeaderThatReadsALocalWrittenBeforeTheLoop) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto intZero = builder.CreateIntConstant(0);
  const auto intOne = builder.CreateIntConstant(1);
  const auto intThree = builder.CreateIntConstant(3);
  const auto count = builder.CreateValue(SLType::Int, Precision::High, IRValueKind::Local, "count");
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  ASSERT_NE(count, INVALID_VALUE_ID);
  builder.Assign({count}, intThree);
  const auto bound = builder.CreateBinary(IRBinaryOp::Add, count, intOne);
  ASSERT_NE(bound, INVALID_VALUE_ID);
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  const auto white = builder.CreateConstruct(
      SLType::Float4, {builder.CreateConstant(1.0f), builder.CreateConstant(1.0f),
                       builder.CreateConstant(1.0f), builder.CreateConstant(1.0f)});
  builder.Assign({sum}, white);
  {
    ProgramIRBuilder::ForScope loop(&builder, intZero, bound, intOne, "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.Assign({sum}, white);
  }
  builder.StoreOutput(output, sum);

  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, RejectsAnOuterLoopHeaderThatReadsAnInnerWrittenValue) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto intZero = builder.CreateIntConstant(0);
  const auto intOne = builder.CreateIntConstant(1);
  const auto count = builder.CreateValue(SLType::Int, Precision::High, IRValueKind::Local, "count");
  ASSERT_NE(count, INVALID_VALUE_ID);
  const auto outerBound = builder.CreateBinary(IRBinaryOp::Add, count, intOne);
  ASSERT_NE(outerBound, INVALID_VALUE_ID);
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  {
    ProgramIRBuilder::ForScope outer(&builder, intZero, outerBound, intOne, "outer");
    ASSERT_NE(outer.counter(), INVALID_VALUE_ID);
    {
      ProgramIRBuilder::ForScope inner(&builder, intZero, intOne, intOne, "inner");
      ASSERT_NE(inner.counter(), INVALID_VALUE_ID);
      builder.Assign({count}, intOne);
    }
  }
  const auto one = builder.CreateConstant(1.0f);
  const auto white = builder.CreateConstruct(SLType::Float4, {one, one, one, one});
  builder.StoreOutput(output, white);

  std::string error;
  EXPECT_FALSE(ValidateProgramIR(builder.IR(), &error));
  EXPECT_NE(error.find("the loop body writes"), std::string::npos) << error;
}

// A shell binds one value per stage role, so the destination color and the clip-space position are
// interned by name: a second read must land on the value the shell already declared instead of
// adding a second local that the body planner would have to rename.
TEST(ProgramIRBuilderTest, InternsTheDestinationColorNameInsteadOfAddingASecondValue) {
  ProgramIRBuilder builder = {};
  const auto first = builder.InternValue(CUSTOM_COLOR_OUTPUT_NAME, SLType::Float4, Precision::High,
                                         IRValueKind::Local);
  const auto second = builder.InternValue(CUSTOM_COLOR_OUTPUT_NAME, SLType::Float4, Precision::High,
                                          IRValueKind::Local);
  ASSERT_NE(first, INVALID_VALUE_ID);
  EXPECT_EQ(first, second);
  EXPECT_EQ(builder.IR().values.size(), 1u);
  EXPECT_FALSE(builder.Failed());
}

TEST(ProgramIRBuilderTest, RejectsInterningOneNameWithAnotherType) {
  ProgramIRBuilder builder = {};
  const auto first =
      builder.InternValue("coordinate", SLType::Float2, Precision::High, IRValueKind::Local);
  ASSERT_NE(first, INVALID_VALUE_ID);
  builder.InternValue("coordinate", SLType::Float3, Precision::High, IRValueKind::Local);
  EXPECT_TRUE(builder.Failed());
}

// The counter is the loop's own state: a body store to it would change the iteration count, and no
// backend prints a phi for it, so the builder refuses the store instead of emitting a shader that
// runs a different number of iterations per driver.
TEST(ProgramIRBuilderTest, RejectsABodyStoreToTheLoopCounter) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto intZero = builder.CreateIntConstant(0);
  const auto intOne = builder.CreateIntConstant(1);
  const auto bound = builder.CreateIntConstant(2);
  {
    ProgramIRBuilder::ForScope loop(&builder, intZero, bound, intOne, "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.Assign({loop.counter()}, intOne);
  }
  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("loop counter"), std::string::npos) << builder.Failure();
}

// The header test is the only exit, so a step that never advances the counter never terminates.
TEST(ProgramIRBuilderTest, RejectsAZeroLoopStep) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(2);
  const auto step = builder.CreateIntConstant(0);
  ProgramIRBuilder::ForScope loop(&builder, zero, bound, step, "index");

  EXPECT_EQ(loop.counter(), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("positive int constant"), std::string::npos)
      << builder.Failure();
  EXPECT_TRUE(builder.IR().fragmentStatements.empty());
}

// A step that comes from a uniform cannot be proven to terminate, so it is refused as well.
TEST(ProgramIRBuilderTest, RejectsANonConstantLoopStep) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateIntConstant(0);
  const auto bound = builder.CreateIntConstant(2);
  const auto step = builder.CreateValue(SLType::Int, Precision::High, IRValueKind::Local, "stride");
  ASSERT_NE(step, INVALID_VALUE_ID);
  ProgramIRBuilder::ForScope loop(&builder, zero, bound, step, "index");

  EXPECT_EQ(loop.counter(), INVALID_VALUE_ID);
  EXPECT_NE(builder.Failure().find("int constant"), std::string::npos) << builder.Failure();
  EXPECT_TRUE(builder.IR().fragmentStatements.empty());
}

// A two-operand test compares two values of one type; a scalar against a vector has no spelling.
TEST(ProgramIRBuilderTest, RejectsATwoOperandBreakTestOnTwoTypes) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto zero4 = builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.CreateBreakWhen(IRConditionOp::LessEqual, zero4, zero);
  }

  EXPECT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("one type"), std::string::npos) << builder.Failure();
}

// A hand-built conditional break is held to the test rule the builder applies when it records one.
TEST(ProgramIRBuilderTest, RejectsAHandBuiltBreakWithoutASecondOperand) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  builder.Assign({sum}, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(4), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    builder.CreateBreakWhen(zero);
  }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sum);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  // The builder hands out its IR read-only and the IR cannot be copied, so the edited program is
  // the builder's own; the object behind the reference is not const.
  auto& ir = const_cast<ProgramIR&>(builder.IR());
  for (auto& statement : ir.fragmentStatements) {
    if (statement.kind == IRStatementKind::BreakWhen) {
      statement.condOp = IRConditionOp::LessEqual;
      statement.condRight = INVALID_VALUE_ID;
    }
  }
  std::string error = {};
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  EXPECT_NE(error.find("unknown value"), std::string::npos) << error;
}

// A hand-built loop header is held to the value table: the body planner and the printer index its
// four ids directly, so a counter outside the table is refused before it can read past it.
TEST(ProgramIRBuilderTest, RejectsAHandBuiltLoopHeaderOutsideTheValueTable) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  const auto sum = builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  builder.Assign({sum}, builder.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&builder, builder.CreateIntConstant(0),
                                    builder.CreateIntConstant(2), builder.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
  }
  const auto output =
      builder.InternValue("fragmentOutput", SLType::Float4, Precision::High, IRValueKind::Local);
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.StoreOutput(output, sum);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  auto& ir = const_cast<ProgramIR&>(builder.IR());
  bool edited = false;
  auto patch = [&](std::vector<IRStatement>& statements) {
    for (auto& statement : statements) {
      if (statement.kind == IRStatementKind::ForLoopBegin) {
        statement.loopCounter = INVALID_VALUE_ID;
        edited = true;
      }
    }
  };
  patch(ir.vertexStatements);
  patch(ir.fragmentStatements);
  ASSERT_TRUE(edited);
  std::string error = {};
  EXPECT_FALSE(ValidateProgramIR(ir, &error));
  EXPECT_NE(error.find("a value the program does not carry"), std::string::npos) << error;
}

}  // namespace tgfx
