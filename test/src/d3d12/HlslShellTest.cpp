/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/hlsl/HLSLPrinter.h"
#include "gpu/ir/ProgramIR.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

// One stage's interface with an array uniform: the case the D3D12 shell copies into a plain
// local, because a cbuffer member is implicitly const and the operator library takes some
// parameters as inout, which Direct3D refuses to bind to a global. The interface the caller owns
// outlives the inputs that point into it.
StageShellInputs MakeInputs(InterfaceIR* interface, ShaderStage stage, std::string_view body) {
  interface->attributes.push_back({"aPosition", SLType::Float2, Precision::High, 0, 0});
  interface->varyings.push_back({"vColor", SLType::Float4, Precision::High, 0, true, 1});
  interface->uniforms.push_back(
      {"Matrix", SLType::Float3x3, Precision::High, ShaderStage::Vertex, 1});
  interface->uniforms.push_back(
      {"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  StageShellInputs inputs = {};
  inputs.stage = stage;
  inputs.interface = interface;
  inputs.body = body;
  return inputs;
}

}  // namespace

TEST(HlslShellTest, ExpandsBroadcastAndReversesRowMajorProduct) {
  ProgramIRBuilder p;
  auto matrix =
      p.AddUniform({"transform", SLType::Float4x4, Precision::High, ShaderStage::Fragment, 1});
  auto vector = p.CreateConstruct(SLType::Float4, {p.CreateConstant(1.f)});
  p.StoreColorOutput(p.CreateBinary(IRBinaryOp::Mul, matrix, vector));
  ASSERT_FALSE(p.Failed()) << p.Failure();
  std::string vs, fs, error;
  ASSERT_TRUE(ProgramBodyPrinter::Print(p.IR(), HLSLPrinter::Dialect(), &vs, &fs, &error)) << error;
  EXPECT_NE(fs.find("mul(float4(1.0, 1.0, 1.0, 1.0), transform)"), std::string::npos) << fs;
}

// Both the cbuffer member and the local copy hang the dimension off the declarator; the
// type-first form (float4[4] Kernel) is not a declaration any HLSL compiler accepts.
TEST(HlslShellTest, HangsAnArrayLocalDimensionOffTheName) {
  InterfaceIR interface = {};
  const auto inputs =
      MakeInputs(&interface, ShaderStage::Fragment, "  tgfx_FragColor = Kernel[0];\n");
  const auto text = HLSLPrinter::PrintStage(HLSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("float4 ub_Kernel[4] : packoffset"), std::string::npos);
  EXPECT_NE(text.find("float4 Kernel[4] = ub_Kernel;"), std::string::npos);
  EXPECT_EQ(text.find("float4[4]"), std::string::npos);
}

// The count-one forms stay as they were: the matrix member keeps its row-major prefix (it decides
// the block layout) while the local copy drops it (a plain local has no layout to decide).
TEST(HlslShellTest, PrintsTheVertexShell) {
  InterfaceIR interface = {};
  const auto inputs = MakeInputs(&interface, ShaderStage::Vertex, "  return float4(1.0);\n");
  const auto text = HLSLPrinter::PrintStage(HLSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("row_major float3x3 ub_Matrix : packoffset("), std::string::npos);
  EXPECT_NE(text.find("float3x3 Matrix = ub_Matrix;"), std::string::npos);
  // The positive assertion above is a substring of the row-major spelling, so only this negative
  // assertion pins the contract its comment states.
  EXPECT_EQ(text.find("row_major float3x3 Matrix"), std::string::npos);
}

// HLSL packs an array element by its natural size while std140 strides every element at 16 bytes,
// so the shell declares the member with four-component elements and the local copies the
// components it reads out of each one.
TEST(HlslShellTest, WidensAScalarArrayToTheStd140Stride) {
  InterfaceIR interface = {};
  UniformIR weights = {"weights", SLType::Float, Precision::High, ShaderStage::Fragment, 4};
  weights.offset = 0;
  weights.arrayStride = 16;
  weights.size = 64;
  interface.uniforms.push_back(weights);
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &interface;
  inputs.body = "  tgfx_FragColor = float4(weights[0], 0, 0, 1);\n";
  const auto text = HLSLPrinter::PrintStage(HLSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("float4 ub_weights[4] : packoffset(c0.x);"), std::string::npos) << text;
  EXPECT_NE(text.find("float weights[4];"), std::string::npos) << text;
  EXPECT_NE(text.find("weights[i] = ub_weights[i].x;"), std::string::npos) << text;
}

// Use both declaration orders and occupy the first fallback name as well.
TEST(HlslShellTest, KeepsUniformMembersDistinctFromAllLocals) {
  for (bool reverse : {false, true}) {
    ProgramIRBuilder builder;
    builder.AddOpUniform(reverse ? "Y" : "ub_Y", SLType::Float4, ShaderStage::Fragment);
    builder.AddOpUniform(reverse ? "ub_Y" : "Y", SLType::Float4, ShaderStage::Fragment);
    builder.AddOpUniform("ub_Y_1", SLType::Float4, ShaderStage::Fragment);
    ASSERT_FALSE(builder.Failed()) << builder.Failure();
    StageShellInputs inputs = {};
    inputs.stage = ShaderStage::Fragment;
    inputs.interface = &builder.Interface();
    inputs.body = "  tgfx_FragColor = ub_Y - Y;\n";
    const auto& dialect = HLSLPrinter::Dialect();
    const auto text = HLSLPrinter::PrintStage(dialect, inputs);
    ASSERT_FALSE(text.empty());
    EXPECT_EQ(text, HLSLPrinter::PrintStage(dialect, inputs));
    EXPECT_NE(text.find("float4 ub_Y_2 : packoffset("), std::string::npos) << text;
    EXPECT_NE(text.find("float4 Y = ub_Y_2;"), std::string::npos) << text;
    EXPECT_NE(text.find("float4 ub_Y = ub_ub_Y;"), std::string::npos) << text;
  }
}

TEST(HlslShellTest, AvoidsTheArrayNameInTheCopyLoop) {
  ProgramIRBuilder builder;
  builder.AddOpUniform("i", SLType::Float, ShaderStage::Fragment, 2);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.Interface();
  inputs.body = "  tgfx_FragColor = float4(i[0], 0, 0, 1);\n";
  const auto text = HLSLPrinter::PrintStage(HLSLPrinter::Dialect(), inputs);
  EXPECT_NE(text.find("i[i1] = ub_i[i1].x;"), std::string::npos) << text;
}

TEST(HlslShellTest, CopiesWidenedArraysFromTheResolvedMember) {
  ProgramIRBuilder builder;
  builder.AddOpUniform("ub_weights", SLType::Float4, ShaderStage::Fragment);
  builder.AddOpUniform("weights", SLType::Float, ShaderStage::Fragment, 4);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = &builder.Interface();
  inputs.body = "  tgfx_FragColor = float4(weights[0], 0, 0, 1);\n";
  const auto text = HLSLPrinter::PrintStage(HLSLPrinter::Dialect(), inputs);
  EXPECT_NE(text.find("float4 ub_weights_1[4] : packoffset(c1.x);"), std::string::npos) << text;
  EXPECT_NE(text.find("weights[i] = ub_weights_1[i].x;"), std::string::npos) << text;
}

}  // namespace tgfx
