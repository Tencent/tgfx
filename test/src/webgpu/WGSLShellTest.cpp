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
#include "gpu/webgpu/WGSLPrinter.h"
#include "gtest/gtest.h"

namespace tgfx {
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

// WGSL strides an array by the element's own alignment while std140 strides every element at 16
// bytes, so the shell declares the member with four-component elements and the local copies the
// components it reads out of each one.
TEST(WGSLShellTest, WidensAScalarArrayToTheStd140Stride) {
  InterfaceIR interface = {};
  interface.uniforms.push_back(PlacedArray("weights", SLType::Float, 4));
  const auto inputs = FragmentInputs(&interface, "  out.tgfx_FragColor = vec4<f32>(1.0);\n");
  const auto text = WGSLPrinter::PrintStage(WGSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("weights: array<vec4<f32>, 4>,"), std::string::npos) << text;
  EXPECT_NE(text.find("var weights: array<f32, 4>;"), std::string::npos) << text;
  EXPECT_NE(text.find("weights[i] = fb.weights[i].x;"), std::string::npos) << text;
}

TEST(WGSLShellTest, WidensATwoComponentArrayToTheStd140Stride) {
  InterfaceIR interface = {};
  interface.uniforms.push_back(PlacedArray("pairs", SLType::Float2, 2));
  const auto inputs = FragmentInputs(&interface, "  out.tgfx_FragColor = vec4<f32>(1.0);\n");
  const auto text = WGSLPrinter::PrintStage(WGSLPrinter::Dialect(), inputs);
  ASSERT_FALSE(text.empty());
  EXPECT_NE(text.find("pairs: array<vec4<f32>, 2>,"), std::string::npos) << text;
  EXPECT_NE(text.find("var pairs: array<vec2<f32>, 2>;"), std::string::npos) << text;
  EXPECT_NE(text.find("pairs[i] = fb.pairs[i].xy;"), std::string::npos) << text;
}

}  // namespace tgfx
