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

#include "VulkanShaderModule.h"
#include <cstring>
#include <vector>
#include "VulkanGPU.h"
#include "core/utils/Log.h"
#include "gpu/ShaderInterface.h"

namespace tgfx {
namespace {

// The first word of every SPIR-V module; the schema word after the id bound must be zero.
constexpr uint32_t SPIRV_MAGIC_NUMBER = 0x07230203u;

}  // namespace

std::shared_ptr<VulkanShaderModule> VulkanShaderModule::Make(
    VulkanGPU* gpu, const ShaderModuleDescriptor& descriptor) {
  if (!gpu) {
    return nullptr;
  }
  auto module = gpu->makeResource<VulkanShaderModule>(gpu, descriptor);
  if (module->vulkanShaderModule() == VK_NULL_HANDLE) {
    return nullptr;
  }
  return module;
}

VulkanShaderModule::VulkanShaderModule(VulkanGPU* gpu, const ShaderModuleDescriptor& descriptor)
    : VaryingShaderModule(ExtractModuleVaryingDecls(descriptor), {}) {
  VkShaderModuleCreateInfo createInfo = {};
  createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;

  if (descriptor.format != ShaderCodeFormat::SPIRV) {
    LOGE(
        "VulkanShaderModule: unsupported shader format; the Vulkan backend only accepts SPIR-V "
        "binaries (compile GLSL offline with glslc).");
    return;
  }
  if (descriptor.binaryData.empty() || descriptor.binaryData.size() % sizeof(uint32_t) != 0) {
    LOGE("VulkanShaderModule: SPIR-V binary is empty or not a multiple of 4 bytes.");
    return;
  }
  // The binary arrives as bytes, so copy it into word storage: reading the string's buffer through
  // a uint32_t pointer is not defined for a buffer that carries no alignment promise.
  std::vector<uint32_t> words(descriptor.binaryData.size() / sizeof(uint32_t));
  std::memcpy(words.data(), descriptor.binaryData.data(), descriptor.binaryData.size());
  if (words.size() < 5 || words[0] != SPIRV_MAGIC_NUMBER || words[4] != 0) {
    LOGE("VulkanShaderModule: the binary is not a SPIR-V module (bad magic number or schema).");
    return;
  }
  // Precompiled SPIR-V carries no parseable GLSL for the runtime slot collection, so the baked
  // block bindings arrive via the descriptor (filled by the pipeline creator from the offline
  // templates' declared bindings).
  setUniformSlots(descriptor.uniformSlots);
  createInfo.codeSize = descriptor.binaryData.size();
  createInfo.pCode = words.data();

  auto result = vkCreateShaderModule(gpu->device(), &createInfo, nullptr, &shaderModule);
  if (result != VK_SUCCESS) {
    LOGE("VulkanShaderModule: vkCreateShaderModule failed.");
    shaderModule = VK_NULL_HANDLE;
  }
}

void VulkanShaderModule::onRelease(VulkanGPU* gpu) {
  if (shaderModule != VK_NULL_HANDLE) {
    vkDestroyShaderModule(gpu->device(), shaderModule, nullptr);
    shaderModule = VK_NULL_HANDLE;
  }
}

}  // namespace tgfx
