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

#include "GeneratedOps.gen.h"
#include "ProgramIRTestUtils.h"
#include "gpu/BlendFormula.h"
#include "gpu/emit/Blend.h"
#include "gpu/emit/ShaderCtx.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(ProgramIRBuilderTest, BindsEveryBlendModeInSourceDestinationOrder) {
  const char* names[] = {
      "XpBlendClear",       "XpBlendSrc",       "XpBlendDst",        "XpBlendSrcOver",
      "XpBlendDstOver",     "XpBlendSrcIn",     "XpBlendDstIn",      "XpBlendSrcOut",
      "XpBlendDstOut",      "XpBlendSrcATop",   "XpBlendDstATop",    "XpBlendXor",
      "XpBlendPlusLighter", "XpBlendModulate",  "XpBlendScreen",     "XpBlendOverlay",
      "XpBlendDarken",      "XpBlendLighten",   "XpBlendColorDodge", "XpBlendColorBurn",
      "XpBlendHardLight",   "XpBlendSoftLight", "XpBlendDifference", "XpBlendExclusion",
      "XpBlendMultiply",    "XpBlendHue",       "XpBlendSaturation", "XpBlendColor",
      "XpBlendLuminosity",  "XpBlendPlusDarker"};
  for (size_t i = 0; i < std::size(names); ++i) {
    SCOPED_TRACE(names[i]);
    const auto mode = static_cast<BlendMode>(i);
    EXPECT_EQ(BlendModeAsCoeff(mode, true), mode <= BlendMode::Screen);
    ProgramIRBuilder p;
    ShaderCtx ctx(p);
    auto src = ctx.splat<Float4>(ctx.constant(0.25f));
    auto dst = ctx.splat<Float4>(ctx.constant(0.75f));
    const auto before = p.IR().fragment.nodes.size();
    auto result = ValueAccess::Use(&p, EmitBlend(ctx, mode, src, dst));
    EXPECT_EQ(p.IR().fragment.nodes.size(), before + 1);
    const auto* node = p.IR().NodeOf(result);
    ASSERT_NE(node, nullptr);
    ASSERT_EQ(node->kind, IRNodeKind::Call);
    auto* desc = FindOperator(static_cast<OperatorID>(node->aux));
    ASSERT_NE(desc, nullptr);
    EXPECT_STREQ(desc->debugName, names[i]);
    auto args = OperandsOfValue(p, result);
    ASSERT_EQ(args.size(), 2u);
    EXPECT_EQ(args[0], ValueAccess::Use(&p, src));
    EXPECT_EQ(args[1], ValueAccess::Use(&p, dst));
    p.StoreColorOutput(result);
    std::string error;
    EXPECT_TRUE(ValidateProgramIR(p.IR(), &error)) << error;
  }
}

TEST(ProgramIRBuilderTest, RejectsForeignValueWithMatchingID) {
  ProgramIRBuilder a, b;
  ShaderCtx ctx(a);
  a.CreateConstant(1.f);
  auto other = Value<Float1>::Make(&b, b.CreateConstant(9.f));
  EXPECT_FALSE(ctx.construct<Float2>(other, other).valid());
  EXPECT_TRUE(a.Failed());
}

TEST(ProgramIRBuilderTest, ChecksMaskBeforeFoldingScalarSwizzle) {
  ProgramIRBuilder p;
  auto x = p.CreateConstant(1.f);
  EXPECT_EQ(p.CreateSwizzle(x, "x"), x);
  EXPECT_EQ(p.CreateSwizzle(x, "y"), INVALID_VALUE_ID);
  EXPECT_TRUE(p.Failed());
}

TEST(ProgramIRBuilderTest, PortableShapes) {
  ProgramIRBuilder p;
  auto x = p.CreateConstant(1.f);
  EXPECT_EQ(p.CreateConstruct(SLType::Float, {x}), x);
  auto v = p.CreateSwizzle(x, "xxxx");
  ASSERT_NE(v, INVALID_VALUE_ID);
  EXPECT_EQ(p.IR().NodeOf(v)->kind, IRNodeKind::Construct);
  EXPECT_EQ(p.IR().NodeOf(v)->operandCount, 4u);
  auto m = p.CreateConstruct(SLType::Float2x2, {x, x, x, x});
  EXPECT_EQ(p.CreateConstruct(SLType::Float4, {m}), INVALID_VALUE_ID);
  for (auto op : {IRBinaryOp::Add, IRBinaryOp::Sub}) {
    EXPECT_EQ(BinaryResult(op, SLType::Float2x2, SLType::Float2x2), SLType::Void);
  }
}

TEST(ProgramIRBuilderTest, PassesLoopCounterToTypedOperator) {
  ProgramIRBuilder p;
  ShaderCtx ctx(p);
  auto v = ctx.splat<Float4>(ctx.constant(1.f));
  auto result = ctx.fold(ctx.constant(1), ctx.constant(3), ctx.constant(0.f), [&](auto i, auto x) {
    return ops::KernelWeight(ctx, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, v, x, i);
  });
  p.StoreColorOutput(ValueAccess::Use(&p, ctx.splat<Float4>(result)));
  ASSERT_FALSE(p.Failed()) << p.Failure();
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(p.IR(), &error)) << error;
  EXPECT_TRUE(ValidateUniformControlFlow(p.IR(), &error)) << error;
}

TEST(ProgramIRBuilderTest, ExplicitNestedState) {
  ProgramIRBuilder p;
  ShaderCtx ctx(p);
  auto x = ctx.constant(1.f), y = ctx.constant(2.f);
  const auto state = ctx.fold(ctx.constant(0), ctx.constant(3), x, [&](auto, auto outer) {
    return ctx.fold(ctx.constant(1), ctx.constant(0), outer, [&](auto, auto inner) {
      return ctx.when(NotEqual(inner, y), inner, [&] { return inner + y; });
    });
  });
  p.StoreColorOutput(ValueAccess::Use(&p, ctx.splat<Float4>(state)));
  ASSERT_FALSE(p.Failed()) << p.Failure();
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(p.IR(), &error)) << error;
  EXPECT_TRUE(ValidateUniformControlFlow(p.IR(), &error)) << error;
}

// ── Pure nodes ────────────────────────────────────────────────────────────────────────────────

TEST(ProgramIRBuilderTest, RejectsInvalidCallsBeforeAppendingOperands) {
  for (int count : {0, 1, 2}) {
    ProgramIRBuilder builder;
    const auto id = builder.CreateConstant(1.f);
    const auto& stage = builder.IR().fragment;
    const auto size = stage.operandPool.size();
    if (count == 0) {
      builder.CreateCall(OperatorID::XpBlendMultiply, {});
      EXPECT_NE(builder.Failure().find("takes 2 arguments"), std::string::npos);
    } else if (count == 1) {
      builder.CreateCall(OperatorID::XpBlendMultiply, {INVALID_VALUE_ID});
      EXPECT_NE(builder.Failure().find("unknown value"), std::string::npos);
    } else {
      builder.CreateCall(OperatorID::XpBlendMultiply, {id, id});
      EXPECT_NE(builder.Failure().find("argument 0"), std::string::npos);
    }
    EXPECT_TRUE(builder.Failed());
    EXPECT_EQ(stage.operandPool.size(), size);
    EXPECT_TRUE(stage.calls.empty());
  }
}

TEST(ProgramIRBuilderTest, BuildsATypedCallAndStoresTheResult) {
  ProgramIRBuilder builder = {};
  const auto input = White(&builder);
  const auto kr = builder.CreateConstant(0.299f);
  const auto kg = builder.CreateConstant(0.587f);
  const auto kb = builder.CreateConstant(0.114f);
  const auto source = input;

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

TEST(ProgramIRBuilderTest, RequiresAnIndexForUniformArrays) {
  ProgramIRBuilder builder;
  auto array =
      builder.AddUniform({"table", SLType::Float4, Precision::High, ShaderStage::Fragment, 2});
  builder.StoreColorOutput(array);
  ASSERT_TRUE(builder.Failed());
  EXPECT_NE(builder.Failure().find("array must be indexed"), std::string::npos);
}

TEST(ProgramIRBuilderTest, SingleElementUniformArrayUsesTheScalarBinding) {
  ProgramIRBuilder builder;
  ShaderCtx ctx(builder);
  auto values = ctx.fragmentUniformArray<Float4, 1>("one");
  const auto value = ValueAccess::Use(&builder, values[0]);
  const auto& uniforms = builder.IR().interface.uniforms;
  ASSERT_EQ(uniforms.size(), 1u);
  EXPECT_EQ(uniforms.front().count, 1u);
  EXPECT_EQ(uniforms.front().value, value);
  builder.StoreColorOutput(value);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  std::string error;
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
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

}  // namespace tgfx
