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

#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/spirv/SPIRVInterfaceLayout.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(SPIRVInterfaceLayoutTest, MapsUniformsAndSamplersToDescriptorSets) {
  ProgramIRBuilder program = {};
  program.AddUniform({"ViewMatrix", SLType::Float4x4, Precision::High, ShaderStage::Vertex, 1});
  program.AddUniform({"Color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  program.AddSampler({"TextureSampler_0", SLType::Texture2DSampler, 0});

  DescriptorLayout layout;
  std::string error = {};
  ASSERT_TRUE(BuildSPIRVInterfaceLayout(program.IR().interface, layout, &error)) << error;
  ASSERT_EQ(layout.bindings().size(), 3u);

  EXPECT_EQ(layout.bindings()[0].kind, DescriptorKind::UniformBuffer);
  EXPECT_EQ(layout.bindings()[0].set, 0u);
  EXPECT_EQ(layout.bindings()[0].binding, 0u);
  EXPECT_EQ(layout.bindings()[0].visibility, ShaderVisibility::Vertex);

  EXPECT_EQ(layout.bindings()[1].kind, DescriptorKind::UniformBuffer);
  EXPECT_EQ(layout.bindings()[1].set, 1u);
  EXPECT_EQ(layout.bindings()[1].binding, 1u);
  EXPECT_EQ(layout.bindings()[1].visibility, ShaderVisibility::Fragment);

  EXPECT_EQ(layout.bindings()[2].kind, DescriptorKind::CombinedImageSampler);
  EXPECT_EQ(layout.bindings()[2].set, 2u);
  EXPECT_EQ(layout.bindings()[2].binding, 0u);
  EXPECT_EQ(layout.bindings()[2].visibility, ShaderVisibility::Fragment);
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

  DescriptorLayout physical;
  ASSERT_TRUE(BuildSPIRVInterfaceLayout(program.Interface(), physical));
  ASSERT_EQ(physical.bindings().size(), 2u);
  for (const auto& binding : physical.bindings()) {
    EXPECT_EQ(binding.kind, DescriptorKind::UniformBuffer);
    const bool vertex = binding.visibility == ShaderVisibility::Vertex;
    EXPECT_EQ(binding.set, vertex ? 0u : 1u);
    EXPECT_EQ(binding.binding, vertex ? 0u : 1u);
  }
}

TEST(SPIRVInterfaceLayoutTest, RejectsDuplicateBindings) {
  InterfaceIR interface = {};
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 1, 64});
  interface.uniformBlocks.push_back({ShaderStage::Fragment, 1, 64});

  DescriptorLayout layout;
  std::string error = {};
  EXPECT_FALSE(BuildSPIRVInterfaceLayout(interface, layout, &error));
  EXPECT_FALSE(error.empty());
}

}  // namespace tgfx
