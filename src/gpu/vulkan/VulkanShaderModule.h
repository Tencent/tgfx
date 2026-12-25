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

#include <memory>
#include "gpu/UniformSlotShaderModule.h"
#include "gpu/vulkan/VulkanAPI.h"
#include "gpu/vulkan/VulkanResource.h"
#include "tgfx/gpu/ShaderModule.h"

namespace tgfx {

class VulkanGPU;

/**
 * Vulkan shader module implementation. Creates a VkShaderModule from a precompiled SPIR-V
 * binary; runtime GLSL compilation is not supported.
 */
class VulkanShaderModule : public UniformSlotShaderModule, public VulkanResource {
 public:
  static std::shared_ptr<VulkanShaderModule> Make(VulkanGPU* gpu,
                                                  const ShaderModuleDescriptor& descriptor);

  /**
   * Creates a module from SPIR-V words the caller already owns, so the internal route skips the byte
   * round trip the public descriptor needs. The stage only names the dump file.
   */
  static std::shared_ptr<VulkanShaderModule> MakeFromWords(
      VulkanGPU* gpu, ShaderStage stage, const std::vector<uint32_t>& words,
      const std::map<std::string, unsigned>& uniformSlots);

  VkShaderModule vulkanShaderModule() const {
    return shaderModule;
  }

 protected:
  void onRelease(VulkanGPU* gpu) override;

 private:
  VulkanShaderModule(VulkanGPU* gpu, const ShaderModuleDescriptor& descriptor);
  VulkanShaderModule(VulkanGPU* gpu, const std::vector<uint32_t>& words,
                     const std::map<std::string, unsigned>& uniformSlots);
  ~VulkanShaderModule() override = default;

  void createFromWords(VulkanGPU* gpu, const std::vector<uint32_t>& words,
                       const std::map<std::string, unsigned>& uniformSlots);

  VkShaderModule shaderModule = VK_NULL_HANDLE;

  friend class VulkanGPU;
};

}  // namespace tgfx
