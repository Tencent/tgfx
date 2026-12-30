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

#include <map>
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/spirv/SPIRVProgramBuilder.h"
#include "gpu/spirv/SPIRVWriter.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

std::map<uint32_t, uint32_t> DescriptorBindings(const std::vector<uint32_t>& words) {
  std::map<uint32_t, uint32_t> sets, bindings, result;
  for (size_t i = 5; i < words.size();) {
    const auto count = words[i] >> 16;
    if (!count || count > words.size() - i) break;
    if ((words[i] & 0xffffu) == spirv::OP_DECORATE && count == 4) {
      const auto target = words[i + 1];
      if (words[i + 2] == spirv::DECORATION_DESCRIPTOR_SET) sets[target] = words[i + 3];
      if (words[i + 2] == spirv::DECORATION_BINDING) bindings[target] = words[i + 3];
    }
    i += count;
  }
  for (const auto& [target, set] : sets) {
    if (bindings.count(target)) result[set] = bindings.at(target);
  }
  return result;
}

}  // namespace

TEST(SPIRVInterfaceLayoutTest, MapsUniformsAndSamplersToDescriptorSets) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Vertex);
  program.StorePosition(
      program.AddUniform({"position", SLType::Float4, Precision::High, ShaderStage::Vertex}));
  program.SetStage(ShaderStage::Fragment);
  const auto color = program.AddUniform({"Color", SLType::Float4});
  const auto sampler = program.AddSampler({"TextureSampler_0", SLType::Texture2DSampler});
  const auto zero = program.CreateConstant(0.0f);
  const auto uv = program.CreateConstruct(SLType::Float2, {zero, zero});
  program.StoreColorOutput(
      program.CreateBinary(IRBinaryOp::Mul, color, program.CreateTextureSample(sampler, uv)));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVProgramModules modules;
  std::string error;
  ASSERT_TRUE(SPIRVProgramBuilder::Build(program.IR(), &modules, &error)) << error;
  EXPECT_EQ(DescriptorBindings(modules.vertex), (std::map<uint32_t, uint32_t>{{0, 0}}));
  EXPECT_EQ(DescriptorBindings(modules.fragment), (std::map<uint32_t, uint32_t>{{1, 1}, {2, 0}}));
  ASSERT_EQ(program.Interface().samplers.size(), 1u);
  EXPECT_EQ(program.Interface().samplers.front().type, SLType::Texture2DSampler);

  auto pipelineLayout = MakeBindingLayout(program.IR().interface);
  ASSERT_EQ(pipelineLayout.uniformBlocks.size(), 2u);
  ASSERT_EQ(pipelineLayout.textureSamplers.size(), 1u);
  EXPECT_EQ(pipelineLayout.uniformBlocks[0].name, VertexUniformBlockName);
  EXPECT_EQ(pipelineLayout.uniformBlocks[1].name, FragmentUniformBlockName);
  EXPECT_EQ(pipelineLayout.textureSamplers[0].name, "TextureSampler_0");
  EXPECT_EQ(pipelineLayout.textureSamplers[0].visibility, ShaderVisibility::Fragment);
  EXPECT_EQ(pipelineLayout.textureSamplers[0].binding, 0u)
      << "samplers use their own dense logical binding space";
}

TEST(SPIRVInterfaceLayoutTest, UniformBindingsDoNotDependOnDeclarationOrder) {
  ProgramIRBuilder program = {};
  program.AddUniform({"Tint", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  auto layout = MakeBindingLayout(program.IR().interface);
  ASSERT_EQ(layout.uniformBlocks.size(), 1u);
  EXPECT_EQ(layout.uniformBlocks[0].binding, 1u);
  EXPECT_EQ(layout.uniformBlocks[0].visibility, ShaderVisibility::Fragment);

  program.AddUniform({"ViewMatrix", SLType::Float4x4, Precision::High, ShaderStage::Vertex, 1});
  layout = MakeBindingLayout(program.IR().interface);
  ASSERT_EQ(layout.uniformBlocks.size(), 2u);
  EXPECT_EQ(layout.uniformBlocks[0].binding, 0u);
  EXPECT_EQ(layout.uniformBlocks[0].visibility, ShaderVisibility::Vertex);
  EXPECT_EQ(layout.uniformBlocks[1].binding, 1u);
  EXPECT_EQ(layout.uniformBlocks[1].visibility, ShaderVisibility::Fragment);
}

TEST(SPIRVInterfaceLayoutTest, RejectsDuplicateBindings) {
  ProgramIRBuilder program;
  auto& interface = program.state.ir.interface;
  interface.uniformBlocks = {{ShaderStage::Vertex, 1, 64}, {ShaderStage::Fragment, 1, 64}};
  interface.samplers = {{"a", SLType::Texture2DSampler, 31}, {"b", SLType::Texture2DSampler, 1}};
  SPIRVProgramModules modules;
  std::string error;
  ASSERT_TRUE(SPIRVProgramBuilder::Build(program.IR(), &modules, &error)) << error;

  interface.uniformBlocks.push_back({ShaderStage::Fragment, 1, 64});
  EXPECT_FALSE(SPIRVProgramBuilder::Build(program.IR(), &modules, &error));
  EXPECT_NE(error.find("set 1 binding 1"), std::string::npos) << error;
  EXPECT_TRUE(modules.vertex.empty());
  EXPECT_TRUE(modules.fragment.empty());

  interface.uniformBlocks.pop_back();
  interface.samplers.push_back({"c", SLType::Texture2DSampler, 31});
  EXPECT_FALSE(SPIRVProgramBuilder::Build(program.IR(), &modules, &error));
  EXPECT_NE(error.find("set 2 binding 31"), std::string::npos) << error;
}

}  // namespace tgfx
