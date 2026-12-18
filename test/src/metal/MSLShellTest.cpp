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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ProgramAssembler.h"
#include "gpu/ir/ProgramIR.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/metal/MSLPrinter.h"
#include "gtest/gtest.h"
#include "tgfx/gpu/RenderPipeline.h"

namespace tgfx {
namespace {

// One stage's interface: an attribute, a uniform array, a plain uniform, a varying pair and a
// sampler, enough to exercise every shared piece the MSL shell spells.
// The interface the caller owns outlives the inputs that point into it.
StageShellInputs MakeInputs(InterfaceIR* interface, ShaderStage stage, std::string_view body,
                            bool readsDestinationColor) {
  interface->attributes.push_back({"aPosition", SLType::Float2, Precision::High, 0, 0});
  interface->varyings.push_back({"uvCoord", SLType::Float2, Precision::High, 0, false, 1});
  interface->varyings.push_back({"vTexSubset", SLType::Float4, Precision::High, 1, true, 2});
  interface->uniforms.push_back(
      {"Matrix", SLType::Float3x3, Precision::High, ShaderStage::Vertex, 1});
  interface->uniforms.push_back(
      {"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  interface->samplers.push_back({"TextureSampler", SLType::Texture2DSampler, 0, 0});
  StageShellInputs inputs = {};
  inputs.stage = stage;
  inputs.interface = interface;
  inputs.body = body;
  inputs.readsDestinationColor = readsDestinationColor;
  return inputs;
}

}  // namespace

TEST(MSLShellTest, PrintsTheVertexShell) {
  InterfaceIR interface = {};
  const auto inputs =
      MakeInputs(&interface, ShaderStage::Vertex, "  gl_Position = vec4(1.0);\n", false);
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("#include <metal_stdlib>"), std::string::npos);
  EXPECT_NE(text.find("struct VertexUniformBlock {"), std::string::npos);
  EXPECT_NE(text.find("float3x3 Matrix;"), std::string::npos);
  EXPECT_NE(text.find("float2 aPosition [[attribute(0)]];"), std::string::npos);
  EXPECT_NE(text.find("float4 vTexSubset [[flat]];"), std::string::npos);
  EXPECT_NE(text.find("vertex VertexOut main0("), std::string::npos);
  EXPECT_NE(text.find("float2 aPosition = in.aPosition;"), std::string::npos);
  EXPECT_NE(text.find("float2 uvCoord = {};"), std::string::npos);
  EXPECT_NE(text.find("out.uvCoord = uvCoord;"), std::string::npos);
}

TEST(MSLShellTest, PrintsTheFragmentShell) {
  InterfaceIR interface = {};
  const auto inputs =
      MakeInputs(&interface, ShaderStage::Fragment, "  tgfx_FragColor = vec4(1.0);\n", false);
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("struct FragmentUniformBlock {"), std::string::npos);
  EXPECT_NE(text.find("spvUnsafeArray<float4, 4> Kernel;"), std::string::npos);
  EXPECT_NE(text.find("spvUnsafeArray<float4, 4> Kernel = fb.Kernel;"), std::string::npos);
  EXPECT_NE(text.find("fragment main0_out main0("), std::string::npos);
  EXPECT_NE(text.find("texture2d<float> TextureSampler_t [[texture(0)]]"), std::string::npos);
  EXPECT_NE(text.find("float4 tgfx_FragColor = float4(0.0);"), std::string::npos);
  EXPECT_NE(text.find("float4 vTexSubset = in.vTexSubset;"), std::string::npos);
  // The coverage output is what carries the pipeline's sample mask: Metal has no fixed-function
  // alternative, and the value arrives as the named function constant.
  EXPECT_NE(text.find("constant uint tgfxSampleMask [[function_constant(" +
                      std::to_string(SampleMaskFunctionConstantIndex) + ")]];"),
            std::string::npos);
  EXPECT_NE(text.find("uint sample_mask [[sample_mask]];"), std::string::npos);
  EXPECT_NE(text.find("out.tgfx_FragColor = tgfx_FragColor;"), std::string::npos);
  EXPECT_NE(text.find("out.sample_mask = tgfxSampleMask;"), std::string::npos);
  EXPECT_NE(text.find("return out;"), std::string::npos);
}

TEST(MSLShellTest, PrintsTheDestinationColorShell) {
  InterfaceIR interface = {};
  const auto inputs =
      MakeInputs(&interface, ShaderStage::Fragment, "  tgfx_FragColor = vec4(1.0);\n", true);
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("float4 tgfx_FragColor [[color(0)]];"), std::string::npos);
  EXPECT_NE(text.find(", float4 tgfx_DstColor [[color(0)]]"), std::string::npos);
  EXPECT_NE(text.find("float4 tgfx_FragColor = tgfx_DstColor;"), std::string::npos);
  EXPECT_NE(text.find("out.tgfx_FragColor = tgfx_FragColor;"), std::string::npos);
}

// std140 starts the next member at +12 behind a vec3, which Metal's float3 cannot express. The
// shell spells that member packed and converts it once, in the local that copies it into the body.
TEST(MSLShellTest, PacksAVec3TheNextMemberFollowsAtTwelve) {
  InterfaceIR interface = {};
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 1, 16, "FilterUniforms"});
  UniformIR color = {"uColor", SLType::Float3, Precision::High, ShaderStage::Fragment, 1};
  color.binding = 1;
  color.offset = 0;
  color.size = 12;
  UniformIR amount = {"uAmount", SLType::Float, Precision::High, ShaderStage::Fragment, 1};
  amount.binding = 1;
  amount.offset = 12;
  amount.size = 4;
  interface.uniforms.push_back(color);
  interface.uniforms.push_back(amount);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &interface;
  inputs.body = "  tgfx_FragColor = vec4(uColor * uAmount, 1.0);\n";
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("struct FilterUniforms {"), std::string::npos);
  EXPECT_NE(text.find("packed_float3 uColor;"), std::string::npos);
  EXPECT_NE(text.find("float uAmount;"), std::string::npos);
  EXPECT_NE(text.find("float3 uColor = float3(fb.uColor);"), std::string::npos);
  EXPECT_EQ(text.find("char _m"), std::string::npos);
}

// A vec3 that follows a scalar aligns to 16 in std140, where a packed vector would start right
// behind the scalar: the shell pads ahead of it so every member keeps its offset.
TEST(MSLShellTest, PadsAVec3ThatFollowsAScalar) {
  InterfaceIR interface = {};
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 1, 32, "Padded"});
  UniformIR head = {"uHead", SLType::Float, Precision::High, ShaderStage::Fragment, 1};
  head.binding = 1;
  head.offset = 0;
  head.size = 4;
  UniformIR color = {"uColor", SLType::Float3, Precision::High, ShaderStage::Fragment, 1};
  color.binding = 1;
  color.offset = 16;
  color.size = 12;
  UniformIR tail = {"uTail", SLType::Float, Precision::High, ShaderStage::Fragment, 1};
  tail.binding = 1;
  tail.offset = 28;
  tail.size = 4;
  interface.uniforms.push_back(head);
  interface.uniforms.push_back(color);
  interface.uniforms.push_back(tail);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &interface;
  inputs.body = "  tgfx_FragColor = vec4(uColor * (uHead + uTail), 1.0);\n";
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("char _m1_pad[12];"), std::string::npos);
  EXPECT_NE(text.find("packed_float3 uColor;"), std::string::npos);
  EXPECT_NE(text.find("float3 uColor = float3(fb.uColor);"), std::string::npos);
}
TEST(MSLShellTest, PrintsTheMathSpellings) {
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto one = builder.CreateConstant(1.0f);
  const auto two = builder.CreateConstant(2.0f);
  const auto matrix =
      builder.AddUniform({"matrix", SLType::Float4x4, Precision::High, ShaderStage::Fragment, 1});
  const auto floored = builder.CreateMath(IRMathOp::Floor, {one});
  const auto arc = builder.CreateMath(IRMathOp::Atan2, {one, two});
  const auto negated = builder.CreateMath(IRMathOp::Negate, {one});
  const auto narrowed = builder.CreateMath(IRMathOp::Mat3FromMat4, {matrix});
  for (const auto value : {floored, arc, negated, narrowed}) {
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
  const auto first = builder.CreateBinary(IRBinaryOp::Add, floored, arc);
  const auto second = builder.CreateBinary(IRBinaryOp::Add, negated, one);
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {first, second, one, x}));

  std::string body = {};
  std::string functions = {};
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), MSLPrinter::Dialect(),
                                               ShaderStage::Fragment, &body, &functions));
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.IR().interface;
  inputs.body = body;
  inputs.functions = functions;
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("floor("), std::string::npos);
  // MSL spells the two-argument arctangent atan2 and has no narrowing matrix constructor, so the
  // first three columns, each narrowed to its first three components, build the matrix.
  EXPECT_NE(text.find("atan2("), std::string::npos);
  EXPECT_NE(text.find("float3x3("), std::string::npos);
  EXPECT_NE(text.find(".columns[0].xyz"), std::string::npos);
  EXPECT_NE(text.find(".columns[2].xyz"), std::string::npos);
  EXPECT_NE(text.find("(-"), std::string::npos);
}

TEST(MSLShellTest, PrintsTheIntegerOperations) {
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
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), MSLPrinter::Dialect(),
                                               ShaderStage::Fragment, &body, &functions));
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.IR().interface;
  inputs.body = body;
  inputs.functions = functions;

  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  // Every language spells them the same way, and an operand on each side keeps a space, so the
  // member of a parameter list cannot match.
  for (const auto* spelling : {" % ", " & ", " | ", " ^ ", " << ", " >> "}) {
    EXPECT_NE(text.find(spelling), std::string::npos) << spelling;
  }
}

TEST(MSLShellTest, PrintsTheBoolSpellings) {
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
  ASSERT_TRUE(ProgramAssembler().assembleStage(builder.IR(), MSLPrinter::Dialect(),
                                               ShaderStage::Fragment, &body, &functions));
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.IR().interface;
  inputs.body = body;
  inputs.functions = functions;
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("true"), std::string::npos);
  EXPECT_NE(text.find("(1.0 < 1.0)"), std::string::npos);
  EXPECT_NE(text.find("&&"), std::string::npos);
  EXPECT_NE(text.find("(!"), std::string::npos);
}

}  // namespace tgfx
