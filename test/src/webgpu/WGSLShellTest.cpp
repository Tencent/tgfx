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

#include <emscripten.h>
#include "gpu/ir/ProgramIR.h"
#include "gpu/webgpu/WGSLPrinter.h"
#include "gtest/gtest.h"

namespace tgfx {

// A non-null shader module can still contain compilation errors. Wait for validation before
// checking the generated source so the error is attributed to the test that produced it.
EM_ASYNC_JS(int, CompileWGSLShell, (const char* source), {
  const device = Module['preinitializedWebGPUDevice'];
  device.pushErrorScope('validation');
  device.createShaderModule({code: UTF8ToString(source)});
  const error = await device.popErrorScope();
  if (error) {
    console.error(error.message);
    return 0;
  }
  return 1;
});

namespace {

// One fragment array uniform with the std140 placement the builder would have assigned it.
UniformIR PlacedArray(const char* name, SLType type, uint32_t count) {
  UniformIR uniform = {name, type, Precision::High, ShaderStage::Fragment, count};
  uniform.offset = 0;
  uniform.arrayStride = 16;
  uniform.size = 16 * count;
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

TEST(WGSLShellTest, PacksSparseSamplerBindingsInDeclarationOrder) {
  InterfaceIR interface = {};
  interface.samplers = {{"imageA", SLType::Texture2DSampler, 5, 0},
                        {"imageB", SLType::Texture2DSampler, 2, 1}};
  const auto inputs = FragmentInputs(&interface, "  tgfx_FragColor = vec4<f32>(1.0);\n");
  const auto text = WGSLPrinter::PrintStage(WGSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_EQ(CompileWGSLShell(text.c_str()), 1) << text;
  EXPECT_NE(text.find("@group(2) @binding(0) var imageA: texture_2d<f32>;"), std::string::npos);
  EXPECT_NE(text.find("@group(2) @binding(1) var imageA_Sampler: sampler;"), std::string::npos);
  EXPECT_NE(text.find("@group(2) @binding(2) var imageB: texture_2d<f32>;"), std::string::npos);
  EXPECT_NE(text.find("@group(2) @binding(3) var imageB_Sampler: sampler;"), std::string::npos);
}

// WGSL strides an array by the element's own alignment while std140 strides every element at 16
// bytes, so the shell declares the member with four-component elements and the local copies the
// components it reads out of each one.
TEST(WGSLShellTest, WidensAScalarArrayToTheStd140Stride) {
  InterfaceIR interface = {};
  interface.uniforms.push_back(PlacedArray("weights", SLType::Float, 4));
  const auto inputs = FragmentInputs(&interface, "  tgfx_FragColor = vec4<f32>(weights[0]);\n");
  const auto text = WGSLPrinter::PrintStage(WGSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_EQ(CompileWGSLShell(text.c_str()), 1) << text;
  EXPECT_NE(text.find("weights: array<vec4<f32>, 4>,"), std::string::npos) << text;
  EXPECT_NE(text.find("var weights: array<f32, 4>;"), std::string::npos) << text;
  EXPECT_NE(text.find("weights[i] = fb.weights[i].x;"), std::string::npos) << text;
}

TEST(WGSLShellTest, AvoidsTheArrayNameInTheCopyLoop) {
  InterfaceIR interface = {};
  interface.uniforms.push_back(PlacedArray("i", SLType::Float, 2));
  const auto inputs = FragmentInputs(&interface, "  tgfx_FragColor = vec4<f32>(i[0]);\n");
  const auto text = WGSLPrinter::PrintStage(WGSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_EQ(CompileWGSLShell(text.c_str()), 1) << text;
  EXPECT_NE(text.find("i[i1] = fb.i[i1].x;"), std::string::npos) << text;
}

TEST(WGSLShellTest, WidensATwoComponentArrayToTheStd140Stride) {
  InterfaceIR interface = {};
  interface.uniforms.push_back(PlacedArray("pairs", SLType::Float2, 2));
  const auto inputs =
      FragmentInputs(&interface, "  tgfx_FragColor = vec4<f32>(pairs[0], 0.0, 1.0);\n");
  const auto text = WGSLPrinter::PrintStage(WGSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_EQ(CompileWGSLShell(text.c_str()), 1) << text;
  EXPECT_NE(text.find("pairs: array<vec4<f32>, 2>,"), std::string::npos) << text;
  EXPECT_NE(text.find("var pairs: array<vec2<f32>, 2>;"), std::string::npos) << text;
  EXPECT_NE(text.find("pairs[i] = fb.pairs[i].xy;"), std::string::npos) << text;
}

}  // namespace tgfx
