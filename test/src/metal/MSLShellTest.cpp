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
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/metal/MSLPrinter.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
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
      {"Matrix", SLType::Float3x3, Precision::High, ShaderStage::Vertex, 1, 0, 0, 48, 48});
  interface->uniforms.push_back(
      {"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4, 1, 0, 64, 16});
  interface->samplers.push_back({"TextureSampler", SLType::Texture2DSampler, 0, 0});
  StageShellInputs inputs = {};
  inputs.stage = stage;
  inputs.interface = interface;
  inputs.body = body;
  inputs.readsDestinationColor = readsDestinationColor;
  return inputs;
}

}  // namespace

TEST(MSLShellTest, RequiresArraySupportOnlyForStagesThatUseIt) {
  const auto& dialect = MSLPrinter::Dialect();
  std::string support;
  ASSERT_TRUE(ShaderLibraryBundle::Get().appendMslArraySupport(&support));
  ASSERT_FALSE(support.empty());
  for (unsigned mask : {3u, 1u, 2u, 0u}) {
    SCOPED_TRACE(mask);
    ProgramIRBuilder builder;
    for (auto stage : {ShaderStage::Vertex, ShaderStage::Fragment}) {
      const bool vertex = stage == ShaderStage::Vertex;
      if (mask & (vertex ? 1u : 2u)) {
        const auto value =
            builder.AddUniform({vertex ? "A" : "B", SLType::Float4, Precision::High, stage, 2});
        ASSERT_NE(value, INVALID_VALUE_ID) << builder.Failure();
      }
    }
    const auto& ir = builder.IR();
    std::string error;
    ASSERT_TRUE(ValidateProgramIR(ir, &error)) << error;
    for (auto stage : {ShaderStage::Vertex, ShaderStage::Fragment}) {
      StageShellInputs inputs = {};
      inputs.stage = stage;
      inputs.interface = &ir.interface;
      const bool needsArray = (mask & (stage == ShaderStage::Vertex ? 1u : 2u)) != 0;
      inputs.functions = "// functions";
      const auto text = MSLPrinter::PrintStage(dialect, inputs);
      ASSERT_FALSE(text.empty());
      const auto start = text.find(support);
      if (needsArray) {
        ASSERT_NE(start, std::string::npos);
        ASSERT_NE(text.find(inputs.functions), std::string::npos);
        EXPECT_LT(text.find("using namespace metal;"), start);
        EXPECT_EQ(text.find(support, start + 1), std::string::npos);
        EXPECT_LT(start, text.find("UniformBlock {"));
        EXPECT_LT(text.find("UniformBlock {"), text.find(inputs.functions));
      } else {
        EXPECT_EQ(start, std::string::npos);
      }
    }
  }
}

TEST(MSLShellTest, RejectsAnIncompatibleArrayStride) {
  InterfaceIR interface;
  const auto inputs = MakeInputs(&interface, ShaderStage::Fragment, "", false);
  interface.uniforms.back().arrayStride = 8;
  EXPECT_TRUE(MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs).empty());
}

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
  EXPECT_EQ(text.find("tgfxSampleMask"), std::string::npos);
  EXPECT_EQ(text.find("[[sample_mask]]"), std::string::npos);
  EXPECT_NE(text.find("out.tgfx_FragColor = tgfx_FragColor;"), std::string::npos);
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

namespace {

// One fragment uniform with the std140 placement the builder would have assigned it.
UniformIR PlacedUniform(const char* name, SLType type, uint32_t offset, uint32_t size) {
  UniformIR uniform = {name, type, Precision::High, ShaderStage::Fragment, 1};
  uniform.offset = offset;
  uniform.size = size;
  uniform.arrayStride = 16;
  return uniform;
}

StageShellInputs FragmentInputs(InterfaceIR* interface, std::string_view body) {
  StageShellInputs inputs = {};
  inputs.stage = ShaderStage::Fragment;
  inputs.interface = interface;
  inputs.body = body;
  return inputs;
}

}  // namespace

// std140 packs the member behind a vec3 at +12 while MSL gives a float3 16 bytes, so the shell
// spells the vec3 packed and the local the body reads widens it back.
TEST(MSLShellTest, PacksAVec3WhoseNextMemberFollowsAtTwelve) {
  InterfaceIR interface = {};
  interface.uniforms.push_back(PlacedUniform("vector3", SLType::Float3, 0, 12));
  interface.uniforms.push_back(PlacedUniform("scalar", SLType::Float, 12, 4));
  const auto inputs = FragmentInputs(&interface, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("packed_float3 vector3;"), std::string::npos) << text;
  EXPECT_NE(text.find("float scalar;"), std::string::npos) << text;
  EXPECT_EQ(text.find("_pad"), std::string::npos) << text;
  EXPECT_NE(text.find("float3 vector3 = float3(fb.vector3);"), std::string::npos) << text;
  EXPECT_NE(text.find("float scalar = fb.scalar;"), std::string::npos) << text;
}

// std140 aligns a vec3 to 16, which is farther than MSL's own packing reaches behind a scalar, so
// the shell emits an inert char[] member in front of it.
TEST(MSLShellTest, PadsAMemberStd140AlignsPastMslPacking) {
  InterfaceIR interface = {};
  interface.uniforms.push_back(PlacedUniform("scalar", SLType::Float, 0, 4));
  interface.uniforms.push_back(PlacedUniform("vector3", SLType::Float3, 16, 12));
  const auto inputs = FragmentInputs(&interface, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("char _m1_pad[12];"), std::string::npos) << text;
  EXPECT_NE(text.find("packed_float3 vector3;"), std::string::npos) << text;
  EXPECT_NE(text.find("float3 vector3 = float3(fb.vector3);"), std::string::npos) << text;
}

// std140 strides every array element at 16 bytes while MSL strides a scalar or two-component
// element by its natural size, so the shell declares the member with four-component elements and
// the local copies the components it reads out of each one.
TEST(MSLShellTest, WidensAScalarArrayToTheStd140Stride) {
  InterfaceIR interface = {};
  UniformIR weights = {"weights", SLType::Float, Precision::High, ShaderStage::Fragment, 4};
  weights.offset = 0;
  weights.arrayStride = 16;
  weights.size = 64;
  interface.uniforms.push_back(weights);
  const auto inputs = FragmentInputs(&interface, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("spvUnsafeArray<float4, 4> weights;"), std::string::npos) << text;
  EXPECT_NE(text.find("spvUnsafeArray<float, 4> weights;"), std::string::npos) << text;
  EXPECT_NE(text.find("weights[i] = fb.weights[i].x;"), std::string::npos) << text;
}

TEST(MSLShellTest, AvoidsUniformNamesInPaddingAndArrayCopies) {
  InterfaceIR interface = {};
  interface.uniforms.push_back(PlacedUniform("_m1_pad", SLType::Float, 0, 4));
  interface.uniforms.push_back(PlacedUniform("vector3", SLType::Float3, 16, 12));
  interface.uniforms.push_back(PlacedUniform("scalar", SLType::Float, 28, 4));
  auto array = PlacedUniform("i", SLType::Float, 32, 32);
  array.count = 2;
  interface.uniforms.push_back(array);
  const auto inputs = FragmentInputs(&interface, "  tgfx_FragColor = vec4(i[0]);\n");
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  EXPECT_NE(text.find("float _m1_pad;"), std::string::npos) << text;
  EXPECT_NE(text.find("char _m1_pad1[12];"), std::string::npos) << text;
  EXPECT_NE(text.find("i[i1] = fb.i[i1].x;"), std::string::npos) << text;
}

TEST(MSLShellTest, WidensATwoComponentArrayToTheStd140Stride) {
  InterfaceIR interface = {};
  UniformIR pairs = {"pairs", SLType::Float2, Precision::High, ShaderStage::Fragment, 2};
  pairs.offset = 0;
  pairs.arrayStride = 16;
  pairs.size = 32;
  interface.uniforms.push_back(pairs);
  const auto inputs = FragmentInputs(&interface, "  tgfx_FragColor = vec4(1.0);\n");
  const auto text = MSLPrinter::PrintStage(MSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("spvUnsafeArray<float4, 2> pairs;"), std::string::npos) << text;
  EXPECT_NE(text.find("spvUnsafeArray<float2, 2> pairs;"), std::string::npos) << text;
  EXPECT_NE(text.find("pairs[i] = fb.pairs[i].xy;"), std::string::npos) << text;
}

}  // namespace tgfx
