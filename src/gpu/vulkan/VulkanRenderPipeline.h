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
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <map>
#include <unordered_map>
#include <unordered_set>
#include "core/utils/Log.h"
#include "gpu/UniformSlotShaderModule.h"
#include "gpu/vulkan/VulkanAPI.h"
#include "gpu/vulkan/VulkanResource.h"
#include "tgfx/gpu/RenderPass.h"
#include "tgfx/gpu/RenderPipeline.h"

namespace tgfx {

class VulkanGPU;

/**
 * Vulkan render pipeline implementation.
 */
class VulkanRenderPipeline : public RenderPipeline, public VulkanResource {
 public:
  static std::shared_ptr<VulkanRenderPipeline> Make(VulkanGPU* gpu,
                                                    const RenderPipelineDescriptor& descriptor);

  VkPipeline vulkanPipeline() const {
    return pipeline;
  }

  /// Returns the VkPipeline matching the given primitive type. When extendedDynamicState is
  /// unavailable, a separate TriangleStrip pipeline variant is created at construction time.
  VkPipeline vulkanPipeline(PrimitiveType type) const {
    if (type == PrimitiveType::TriangleStrip) {
      DEBUG_ASSERT(stripPipeline != VK_NULL_HANDLE);
      return stripPipeline;
    }
    return pipeline;
  }

  VkPipelineLayout vulkanPipelineLayout() const {
    return pipelineLayout;
  }

  /// Returns the descriptor set layout for the vertex UBO set (descriptor set 0).
  VkDescriptorSetLayout vulkanVertexUboSetLayout() const {
    return vertexUboSetLayout;
  }

  /// Returns the descriptor set layout for the fragment UBO set (descriptor set 1).
  VkDescriptorSetLayout vulkanFragmentUboSetLayout() const {
    return fragmentUboSetLayout;
  }

  /// Returns the descriptor set layout for the texture sampler set (descriptor set 2).
  VkDescriptorSetLayout vulkanTextureSetLayout() const {
    return textureSetLayout;
  }

  /// Returns the per-stage physical UBO slots for the given public logical binding, or nullptr if
  /// the pipeline does not use that binding.
  const UniformSlotMapping* getUniformSlots(unsigned binding) const;

  const std::unordered_set<unsigned>& getTextureBindings() const {
    return textureBindingSet;
  }

  /// The declared sampler bindings in declaration order: the i-th entry is the binding the
  /// generic layer's i-th setTexture() call targets. The generic layer numbers the samplers
  /// sequentially, so the declaration order — not the binding numbers — is the contract
  /// between the two layers.
  const std::vector<unsigned>& getTextureBindingOrder() const {
    return textureBindingOrder;
  }

  /// The physical descriptor unit a public logical sampler binding occupies, or UINT32_MAX when the
  /// pipeline does not declare it.
  uint32_t getTextureUnit(unsigned binding) const;

 protected:
  void onRelease(VulkanGPU* gpu) override;

 private:
  VulkanRenderPipeline(VulkanGPU* gpu, const RenderPipelineDescriptor& descriptor);
  ~VulkanRenderPipeline() override = default;

  bool createDescriptorSetLayouts(VulkanGPU* gpu, const RenderPipelineDescriptor& descriptor);
  bool createPipelineLayout(VulkanGPU* gpu);
  bool createPipeline(VulkanGPU* gpu, const RenderPipelineDescriptor& descriptor,
                      VkPrimitiveTopology topology, VkPipeline* outPipeline);

  VkPipeline pipeline = VK_NULL_HANDLE;
  VkPipeline stripPipeline = VK_NULL_HANDLE;
  VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout vertexUboSetLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout fragmentUboSetLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout textureSetLayout = VK_NULL_HANDLE;
  std::map<unsigned, UniformSlotMapping> uniformSlots = {};
  std::unordered_set<unsigned> textureBindingSet = {};
  std::vector<unsigned> textureBindingOrder = {};
  std::unordered_map<unsigned, uint32_t> textureUnits = {};

  friend class VulkanGPU;
};

}  // namespace tgfx
