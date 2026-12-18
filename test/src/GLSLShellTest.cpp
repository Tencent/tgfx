/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ProgramAssembler.h"
#include "gpu/ShaderCaps.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/glsl/GLSLShellFacts.h"
#include "gpu/ir/ProgramIR.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/printers/HLSLDialect.h"
#include "gpu/printers/WGSLDialect.h"
#include "gtest/gtest.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/GPU.h"
#include "utils/ContextScope.h"
#include "utils/NativeShader.h"

namespace tgfx {
namespace {

// One stage's interface: a varying, a uniform, a sampler and the color output, enough to exercise
// every shared piece the GLSL shell spells. The interface and the facts the caller owns outlive
// the inputs that point into them.
StageShellInputs MakeInputs(InterfaceIR* interface, GLSLShellFacts* facts, std::string_view body) {
  interface->varyings.push_back({"uvCoord", SLType::Float2, Precision::High, 0, false, 1});
  interface->uniforms.push_back(
      {"Color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  interface->samplers.push_back({"TextureSampler", SLType::Texture2DSampler, 0, 0});
  facts->declareColorOutput(false);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = interface;
  inputs.body = body;
  inputs.glslFacts = facts;
  return inputs;
}

}  // namespace

TEST(GLSLShellTest, PrintsTheDesktopShellWithoutPrecisionQualifiers) {
  InterfaceIR interface = {};
  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 150";
  const auto inputs = MakeInputs(&interface, &facts, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("#version 150"), std::string::npos);
  EXPECT_EQ(text.find("precision "), std::string::npos)
      << "a desktop device carries no precision qualifier";
  EXPECT_EQ(text.find("highp"), std::string::npos);
  EXPECT_NE(text.find("layout(std140) uniform FragmentUniformBlock {"), std::string::npos);
  EXPECT_NE(text.find("    vec4 Color;"), std::string::npos);
  EXPECT_NE(text.find("uniform sampler2D TextureSampler;"), std::string::npos);
  EXPECT_NE(text.find("in vec2 uvCoord;"), std::string::npos);
  EXPECT_NE(text.find("out vec4 tgfx_FragColor;"), std::string::npos);
  EXPECT_NE(text.find("void main() {"), std::string::npos);
}

TEST(GLSLShellTest, PrintsThePrecisionPrologueOnAnESDevice) {
  InterfaceIR interface = {};
  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 300 es";
  facts.precisionQualifier = "precision mediump float;";
  const auto inputs = MakeInputs(&interface, &facts, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(true), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("#version 300 es"), std::string::npos);
  EXPECT_NE(text.find("precision mediump float;"), std::string::npos);
  EXPECT_NE(text.find("layout(std140) uniform FragmentUniformBlock {"), std::string::npos);
  EXPECT_NE(text.find("    highp vec4 Color;"), std::string::npos);
  EXPECT_NE(text.find("uniform sampler2D TextureSampler;"), std::string::npos);
  EXPECT_NE(text.find("in highp vec2 uvCoord;"), std::string::npos);
  EXPECT_NE(text.find("out highp vec4 tgfx_FragColor;"), std::string::npos);
}

// Both device classes, on any machine: the desktop form carries no precision line and the ES form
// carries the shared default, and an ES device ignores the desktop override.
TEST(GLSLShellTest, BuildsBothPrologueFormsWithoutADevice) {
  EXPECT_EQ(GLSLPrologueText("#version 300 es", true, "precision mediump float;", nullptr),
            "#version 300 es\nprecision mediump float;\n\n");
  EXPECT_EQ(GLSLPrologueText("#version 300 es", true, "precision mediump float;", "#version 330"),
            "#version 300 es\nprecision mediump float;\n\n");
  EXPECT_EQ(GLSLPrologueText("#version 150", false, "", nullptr), "#version 150\n\n");
  EXPECT_EQ(GLSLPrologueText("#version 150", false, "", "#version 330"), "#version 330\n\n");
}

// The uniform block prints its members in the order the IR laid them out, so a GLSL compiler's own
// std140 placement (the language has no per-member offset to pin) matches the offsets the CPU
// uploads.
TEST(GLSLShellTest, PrintsUniformMembersInLayoutOrder) {
  ProgramIRBuilder builder = {};
  ASSERT_NE(
      builder.AddUniform({"alpha", SLType::Float4, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(builder.AddUniform({"beta", SLType::Float3, Precision::High, ShaderStage::Fragment, 1}),
            INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"gamma", SLType::Float4, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(
      builder.AddUniform({"delta", SLType::Float4, Precision::High, ShaderStage::Fragment, 2}),
      INVALID_VALUE_ID);
  const auto& uniforms = builder.IR().interface.uniforms;
  ASSERT_EQ(uniforms.size(), 4u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[1].offset, 16u);
  EXPECT_EQ(uniforms[2].offset, 32u);
  EXPECT_EQ(uniforms[3].offset, 48u);
  EXPECT_EQ(uniforms[3].arrayStride, 16u);

  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 150";
  facts.declareColorOutput(false);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.Interface();
  inputs.body = "  tgfx_FragColor = vec4(1.0);\n";
  inputs.glslFacts = &facts;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  const auto alphaPos = text.find("alpha");
  const auto betaPos = text.find("beta");
  const auto gammaPos = text.find("gamma");
  const auto deltaPos = text.find("delta");
  ASSERT_NE(alphaPos, std::string::npos);
  ASSERT_NE(betaPos, std::string::npos);
  ASSERT_NE(gammaPos, std::string::npos);
  ASSERT_NE(deltaPos, std::string::npos);
  EXPECT_LT(alphaPos, betaPos);
  EXPECT_LT(betaPos, gammaPos);
  EXPECT_LT(gammaPos, deltaPos);
}

// The hand-written test shaders take their prologue from ShaderCaps the way the generated stages
// do, so a desktop device prints no precision line and an ES device prints the same default the
// stages carry.
TEST(GLSLShellTest, TheTestPrologueFollowsTheDevicePrecisionAuthority) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  const auto* caps = context->shaderCaps();
  ASSERT_NE(caps, nullptr);
  const auto prologue = GLSLPrologue(context->gpu());
  if (context->backend() != Backend::OpenGL) {
    EXPECT_TRUE(prologue.empty());
    return;
  }
  EXPECT_NE(prologue.find(caps->versionDeclString), std::string::npos);
  if (caps->usesPrecisionModifiers) {
    EXPECT_NE(prologue.find("precision mediump float;"), std::string::npos);
  } else {
    EXPECT_EQ(prologue.find("precision "), std::string::npos);
  }
}
TEST(GLSLShellTest, PrintsTheMathSpellings) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto two = builder.CreateConstant(2.0f);
  const auto matrix =
      builder.AddUniform({"matrix", SLType::Float4x4, Precision::High, ShaderStage::Fragment, 1});
  const auto floored = builder.CreateMath(IRMathOp::Floor, {one});
  const auto rooted = builder.CreateMath(IRMathOp::Sqrt, {two});
  const auto cosined = builder.CreateMath(IRMathOp::Cos, {one});
  const auto sined = builder.CreateMath(IRMathOp::Sin, {two});
  const auto negated = builder.CreateMath(IRMathOp::Negate, {one});
  const auto arc = builder.CreateMath(IRMathOp::Atan2, {one, two});
  const auto narrowed = builder.CreateMath(IRMathOp::Mat3FromMat4, {matrix});
  for (const auto value : {floored, rooted, cosined, sined, negated, arc, narrowed}) {
    ASSERT_NE(value, INVALID_VALUE_ID);
  }
  // The narrowing has to be read for the printer to emit it: a matrix times a vector, then one
  // component of the product.
  const auto vector = builder.CreateConstruct(SLType::Float3, {one, one, one});
  ASSERT_NE(vector, INVALID_VALUE_ID);
  const auto product = builder.CreateBinary(IRBinaryOp::Mul, narrowed, vector);
  ASSERT_NE(product, INVALID_VALUE_ID);
  const auto x = builder.CreateSwizzle(product, "x");
  ASSERT_NE(x, INVALID_VALUE_ID);
  // Every math node has to reach the output, or the printer leaves it out as a dead node.
  const auto first = builder.CreateBinary(IRBinaryOp::Add, floored, rooted);
  const auto second = builder.CreateBinary(IRBinaryOp::Add, cosined, sined);
  const auto third = builder.CreateBinary(IRBinaryOp::Add, arc, negated);
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  ASSERT_NE(third, INVALID_VALUE_ID);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {first, second, third, x}));

  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), GLSLPrinter::Dialect(false),
                                               ShaderStage::Fragment, &body, &functions));
  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 150";
  facts.declareColorOutput(false);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.IR().interface;
  inputs.body = body;
  inputs.functions = functions;
  inputs.glslFacts = &facts;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("floor("), std::string::npos);
  EXPECT_NE(text.find("sqrt("), std::string::npos);
  EXPECT_NE(text.find("cos("), std::string::npos);
  EXPECT_NE(text.find("sin("), std::string::npos);
  // GLSL spells the two-argument arctangent atan, and narrows a matrix with its own constructor.
  EXPECT_NE(text.find("atan("), std::string::npos);
  EXPECT_NE(text.find("mat3("), std::string::npos);
  EXPECT_NE(text.find("(-"), std::string::npos);
}

TEST(GLSLShellTest, PrintsTheIntegerOperations) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto three = builder.CreateIntConstant(3);
  const auto two = builder.CreateIntConstant(2);
  std::vector<ValueID> floats = {};
  for (const auto op : {IRBinaryOp::Rem, IRBinaryOp::BitAnd, IRBinaryOp::BitOr, IRBinaryOp::BitXor,
                        IRBinaryOp::ShiftLeft, IRBinaryOp::ShiftRight}) {
    const auto value = builder.CreateBinary(op, three, two);
    ASSERT_NE(value, INVALID_VALUE_ID);
    const auto asFloat = builder.CreateConvert(value, SLType::Float);
    ASSERT_NE(asFloat, INVALID_VALUE_ID);
    floats.push_back(asFloat);
  }
  // Six values reach a four-component output through two sums.
  const auto first = builder.CreateBinary(IRBinaryOp::Add, floats[0], floats[1]);
  const auto second = builder.CreateBinary(IRBinaryOp::Add, floats[2], floats[3]);
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  builder.StoreColorOutput(
      builder.CreateConstruct(SLType::Float4, {first, second, floats[4], floats[5]}));
  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), GLSLPrinter::Dialect(false),
                                               ShaderStage::Fragment, &body, &functions));
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.IR().interface;
  inputs.body = body;
  inputs.functions = functions;
  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 150";
  facts.declareColorOutput(false);
  inputs.glslFacts = &facts;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  // Every language spells them the same way, and an operand on each side keeps a space, so the
  // member of a parameter list cannot match.
  for (const auto* spelling : {" % ", " & ", " | ", " ^ ", " << ", " >> "}) {
    EXPECT_NE(text.find(spelling), std::string::npos) << spelling;
  }
}

TEST(GLSLShellTest, PrintsTheBoolSpellings) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto yes = builder.CreateBoolConstant(true);
  const auto less = builder.CreateCompare(IRCompareOp::Less, one, one);
  const auto both = builder.CreateLogical(IRLogicalOp::And, {less, yes});
  const auto negated = builder.CreateLogical(IRLogicalOp::Not, {less});
  const auto first = builder.CreateConvert(both, SLType::Float);
  const auto second = builder.CreateConvert(negated, SLType::Float);
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {first, second, one, one}));

  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), GLSLPrinter::Dialect(false),
                                               ShaderStage::Fragment, &body, &functions));
  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 150";
  facts.declareColorOutput(false);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.IR().interface;
  inputs.body = body;
  inputs.functions = functions;
  inputs.glslFacts = &facts;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("true"), std::string::npos);
  EXPECT_NE(text.find("(1.0 < 1.0)"), std::string::npos);
  EXPECT_NE(text.find("&&"), std::string::npos);
  EXPECT_NE(text.find("(!"), std::string::npos);
}

TEST(GLSLShellTest, CastsTheShiftAmountTheWayWGSLRequires) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto value = builder.CreateIntConstant(12);
  const auto amount = builder.CreateIntConstant(2);
  const auto shifted = builder.CreateBinary(IRBinaryOp::ShiftRight, value, amount);
  const auto asFloat = builder.CreateConvert(shifted, SLType::Float);
  ASSERT_NE(asFloat, INVALID_VALUE_ID);
  builder.StoreColorOutput(
      builder.CreateConstruct(SLType::Float4, {asFloat, asFloat, asFloat, asFloat}));

  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), WGSLDialect(), ShaderStage::Fragment,
                                               &body, &functions));
  // WGSL takes an unsigned shift amount; the other languages read the int one as it is.
  EXPECT_NE(body.find("u32("), std::string::npos) << body;
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), GLSLPrinter::Dialect(false),
                                               ShaderStage::Fragment, &body, &functions));
  EXPECT_EQ(body.find("u32("), std::string::npos) << body;
}

TEST(GLSLShellTest, PrintsTheDerivativeAndTranscendentalSpellings) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto derived = builder.CreateDerivative(IRDerivativeOp::Dx, one);
  const auto rooted = builder.CreateMath(IRMathOp::InverseSqrt, {one});
  const auto exponential = builder.CreateMath(IRMathOp::Exp, {one});
  ASSERT_NE(derived, INVALID_VALUE_ID);
  ASSERT_NE(rooted, INVALID_VALUE_ID);
  ASSERT_NE(exponential, INVALID_VALUE_ID);
  const auto first = builder.CreateBinary(IRBinaryOp::Add, derived, rooted);
  const auto second = builder.CreateBinary(IRBinaryOp::Add, exponential, one);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {first, second, one, one}));

  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), WGSLDialect(), ShaderStage::Fragment,
                                               &body, &functions));
  EXPECT_NE(body.find("dpdx("), std::string::npos) << body;
  EXPECT_NE(body.find("inverseSqrt("), std::string::npos) << body;

  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 150";
  facts.declareColorOutput(false);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.IR().interface;
  inputs.body = body;
  inputs.functions = functions;
  inputs.glslFacts = &facts;
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), GLSLPrinter::Dialect(false),
                                               ShaderStage::Fragment, &body, &functions));
  inputs.body = body;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("dFdx("), std::string::npos) << text;
  EXPECT_NE(text.find("inversesqrt("), std::string::npos) << text;
  EXPECT_NE(text.find("exp("), std::string::npos) << text;
}

TEST(GLSLShellTest, PrintsTheExplicitLevelAndTexelReads) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto sampler = builder.AddSampler({"sTexture", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto one = builder.CreateConstant(1.0f);
  const auto coordinate = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto lod = builder.CreateConstant(2.0f);
  const auto lifted = builder.CreateTextureSampleLod(sampler, coordinate, lod);
  const auto intCoordinate = builder.CreateConstruct(
      SLType::Int2, {builder.CreateIntConstant(0), builder.CreateIntConstant(1)});
  const auto level = builder.CreateIntConstant(0);
  const auto texel = builder.CreateTextureFetch(sampler, intCoordinate, level);
  ASSERT_NE(lifted, INVALID_VALUE_ID) << builder.Failure();
  ASSERT_NE(texel, INVALID_VALUE_ID) << builder.Failure();
  builder.StoreColorOutput(builder.CreateBinary(IRBinaryOp::Add, lifted, texel));

  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), WGSLDialect(), ShaderStage::Fragment,
                                               &body, &functions));
  EXPECT_NE(body.find("textureSampleLevel("), std::string::npos) << body;
  EXPECT_NE(body.find("textureLoad("), std::string::npos) << body;

  GLSLShellFacts facts = {};
  facts.versionDecl = "#version 150";
  facts.declareColorOutput(false);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.IR().interface;
  inputs.body = body;
  inputs.functions = functions;
  inputs.glslFacts = &facts;
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), GLSLPrinter::Dialect(false),
                                               ShaderStage::Fragment, &body, &functions));
  inputs.body = body;
  const auto text = GLSLPrinter::PrintStage(GLSLPrinter::Dialect(false), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("textureLod("), std::string::npos) << text;
  EXPECT_NE(text.find("texelFetch("), std::string::npos) << text;
}

TEST(GLSLShellTest, PrintsTheHLSLDialectBody) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto sampler = builder.AddSampler({"sTexture", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto one = builder.CreateConstant(1.0f);
  const auto coordinate = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto lodged =
      builder.CreateTextureSampleLod(sampler, coordinate, builder.CreateConstant(2.0f));
  const auto plain = builder.CreateTextureSample(sampler, coordinate);
  const auto intCoordinate = builder.CreateConstruct(
      SLType::Int2, {builder.CreateIntConstant(0), builder.CreateIntConstant(1)});
  const auto fetched =
      builder.CreateTextureFetch(sampler, intCoordinate, builder.CreateIntConstant(0));
  const auto derived = builder.CreateDerivative(IRDerivativeOp::Dx, one);
  const auto rooted = builder.CreateMath(IRMathOp::InverseSqrt, {one});
  for (const auto value : {lodged, plain, fetched, derived, rooted}) {
    ASSERT_NE(value, INVALID_VALUE_ID) << builder.Failure();
  }
  const auto first = builder.CreateBinary(IRBinaryOp::Add, lodged, plain);
  const auto tail = builder.CreateConstruct(SLType::Float4, {derived, rooted, derived, rooted});
  ASSERT_NE(first, INVALID_VALUE_ID) << builder.Failure();
  ASSERT_NE(tail, INVALID_VALUE_ID) << builder.Failure();
  const auto second = builder.CreateBinary(IRBinaryOp::Add, fetched, tail);
  ASSERT_NE(second, INVALID_VALUE_ID) << builder.Failure();
  builder.StoreColorOutput(builder.CreateBinary(IRBinaryOp::Add, first, second));

  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), HLSLDialect(), ShaderStage::Fragment,
                                               &body, &functions));
  EXPECT_NE(body.find(".SampleLevel("), std::string::npos) << body;
  EXPECT_NE(body.find(".Sample("), std::string::npos) << body;
  EXPECT_NE(body.find(".Load(int3("), std::string::npos) << body;
  EXPECT_NE(body.find("ddx("), std::string::npos) << body;
  EXPECT_NE(body.find("rsqrt("), std::string::npos) << body;
}

TEST(GLSLShellTest, PrintsTheUnsignedSpellings) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto three = builder.CreateUintConstant(3u);
  const auto two = builder.CreateUintConstant(2u);
  const auto shifted = builder.CreateBinary(IRBinaryOp::ShiftRight, three, two);
  const auto pair = builder.CreateConstruct(SLType::Uint2, {three, two});
  const auto asFloat = builder.CreateConvert(shifted, SLType::Float);
  const auto pairAsFloat = builder.CreateConvert(pair, SLType::Float2);
  ASSERT_NE(asFloat, INVALID_VALUE_ID) << builder.Failure();
  ASSERT_NE(pairAsFloat, INVALID_VALUE_ID) << builder.Failure();
  const auto first = builder.CreateConstruct(SLType::Float2, {asFloat, asFloat});
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {first, pairAsFloat}));

  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), WGSLDialect(), ShaderStage::Fragment,
                                               &body, &functions));
  EXPECT_NE(body.find("u32("), std::string::npos) << body;
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), GLSLPrinter::Dialect(false),
                                               ShaderStage::Fragment, &body, &functions));
  // The unsigned literal carries its suffix, which every language here reads the same way.
  EXPECT_NE(body.find("3u"), std::string::npos) << body;
  EXPECT_NE(body.find("uvec2("), std::string::npos) << body;
}

TEST(GLSLShellTest, PrintsTheGradientReadInEveryDialect) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto sampler = builder.AddSampler({"sTexture", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto one = builder.CreateConstant(1.0f);
  const auto coordinate = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto gradient = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto read = builder.CreateTextureSampleGrad(sampler, coordinate, gradient, gradient);
  ASSERT_NE(read, INVALID_VALUE_ID) << builder.Failure();
  builder.StoreColorOutput(read);

  std::string body = {};
  std::string functions = {};
  const auto spellings = [&](const TextDialect& dialect, const char* expected) {
    body.clear();
    functions.clear();
    ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), dialect, ShaderStage::Fragment,
                                                 &body, &functions));
    EXPECT_NE(body.find(expected), std::string::npos) << expected << " not in:\n" << body;
  };
  spellings(GLSLPrinter::Dialect(false), "textureGrad(");
  spellings(WGSLDialect(), "textureSampleGrad(");
  spellings(HLSLDialect(), ".SampleGrad(");
}

TEST(GLSLShellTest, PrintsTheTextureSizeInEveryDialect) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto sampler = builder.AddSampler({"sTexture", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto size = builder.CreateTextureSize(sampler, builder.CreateIntConstant(0));
  ASSERT_NE(size, INVALID_VALUE_ID) << builder.Failure();
  const auto asFloat = builder.CreateConvert(size, SLType::Float2);
  ASSERT_NE(asFloat, INVALID_VALUE_ID) << builder.Failure();
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {asFloat, asFloat}));

  std::string body = {};
  std::string functions = {};
  const auto spellings = [&](const TextDialect& dialect, const char* expected) {
    body.clear();
    functions.clear();
    ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), dialect, ShaderStage::Fragment,
                                                 &body, &functions));
    EXPECT_NE(body.find(expected), std::string::npos) << expected << " not in:\n" << body;
  };
  spellings(GLSLPrinter::Dialect(false), "textureSize(");
  spellings(WGSLDialect(), "textureDimensions(");
  spellings(HLSLDialect(), "tgfxTextureSize(");
}

TEST(GLSLShellTest, PrintsPowSmoothStepAndMix) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto pair = builder.CreateConstruct(SLType::Float2, {one, one});
  const auto power = builder.CreateMath(IRMathOp::Pow, {pair, one});
  const auto ramp = builder.CreateMath(IRMathOp::SmoothStep, {one, pair, pair});
  const auto blend = builder.CreateMath(IRMathOp::Mix, {power, ramp, one});
  ASSERT_NE(blend, INVALID_VALUE_ID) << builder.Failure();
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {blend, blend}));

  std::string body = {};
  std::string functions = {};
  for (const auto* dialect : {&WGSLDialect(), &HLSLDialect(), &GLSLPrinter::Dialect(false)}) {
    ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), *dialect, ShaderStage::Fragment,
                                                 &body, &functions));
    for (const auto* spelling : {"pow(", "smoothstep(", "mix("}) {
      EXPECT_NE(body.find(spelling), std::string::npos) << spelling << " not in:\n" << body;
    }
  }
}

}  // namespace tgfx
