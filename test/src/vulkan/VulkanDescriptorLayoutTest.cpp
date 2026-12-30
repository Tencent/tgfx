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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/UniformSlotShaderModule.h"
#include "gpu/vulkan/VulkanInterfaceLayout.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(VulkanDescriptorLayoutTest, MapsSharedUniformAndSparseTexturesToPhysicalSlots) {
  std::map<unsigned, UniformSlotMapping> uniforms = {{13, {7, 2}}};
  std::vector<BindingEntry> textures = {{"first", 31, ShaderVisibility::VertexFragment},
                                        {"second", 4, ShaderVisibility::Fragment}};
  std::unordered_map<unsigned, uint32_t> units;
  DescriptorLayout layout;
  std::string error;
  ASSERT_TRUE(VulkanInterfaceLayout::Build(uniforms, textures, units, layout, error)) << error;
  ASSERT_EQ(units.size(), 2u);
  EXPECT_EQ(units.at(31), 0u);
  EXPECT_EQ(units.at(4), 1u);
  const auto& bindings = layout.bindings();
  ASSERT_EQ(bindings.size(), 4u);
  EXPECT_EQ(bindings[0].kind, DescriptorKind::UniformBuffer);
  EXPECT_EQ(bindings[0].set, 0u);
  EXPECT_EQ(bindings[0].binding, 7u);
  EXPECT_EQ(bindings[0].visibility, ShaderVisibility::Vertex);
  EXPECT_EQ(bindings[1].kind, DescriptorKind::UniformBuffer);
  EXPECT_EQ(bindings[1].set, 1u);
  EXPECT_EQ(bindings[1].binding, 2u);
  EXPECT_EQ(bindings[1].visibility, ShaderVisibility::Fragment);
  for (size_t i = 0; i < textures.size(); ++i) {
    const auto& binding = bindings[2 + i];
    EXPECT_EQ(binding.kind, DescriptorKind::CombinedImageSampler);
    EXPECT_EQ(binding.set, 2u);
    EXPECT_EQ(binding.binding, units.at(textures[i].binding));
    EXPECT_EQ(binding.visibility, textures[i].visibility);
  }
}

TEST(VulkanDescriptorLayoutTest, ChecksDuplicatesWithinEachBindingSpace) {
  std::unordered_map<unsigned, uint32_t> units;
  DescriptorLayout layout;
  std::string error;
  EXPECT_FALSE(VulkanInterfaceLayout::Build({}, {{"a", 8}, {"b", 8}}, units, layout, error));
  EXPECT_NE(error.find("texture binding 8"), std::string::npos);
  EXPECT_FALSE(
      VulkanInterfaceLayout::Build({{0, {5, {}}}, {1, {5, {}}}}, {}, units, layout, error));
  EXPECT_NE(error.find("set 0 binding 5"), std::string::npos);
  ASSERT_TRUE(VulkanInterfaceLayout::Build({{1, {0, 0}}}, {{"tex", 1}}, units, layout, error));
  ASSERT_EQ(layout.bindings().size(), 3u);
  for (const auto& binding : layout.bindings()) {
    EXPECT_EQ(binding.binding, 0u);
  }
  ASSERT_TRUE(VulkanInterfaceLayout::Build({}, {}, units, layout, error));
  EXPECT_TRUE(units.empty());
  EXPECT_TRUE(layout.bindings().empty());
}
}  // namespace tgfx
