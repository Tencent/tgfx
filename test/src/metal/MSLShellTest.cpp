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

#include "gpu/ir/ProgramIR.h"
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
  // The trailing fields are stored, read and the value id both stages share.
  interface->varyings.push_back(
      {"uvCoord", SLType::Float2, Precision::High, 0, false, false, false, 1});
  interface->varyings.push_back(
      {"vTexSubset", SLType::Float4, Precision::High, 1, true, false, false, 2});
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

}  // namespace tgfx
