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
#include "gpu/ShaderDump.h"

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

std::shared_ptr<VulkanShaderModule> VulkanShaderModule::MakeFromWords(
    VulkanGPU* gpu, ShaderStage stage, const std::vector<uint32_t>& words,
    const std::map<std::string, unsigned>& uniformSlots) {
  if (!gpu) {
    return nullptr;
  }
  if (ShaderDump::ShaderDirectory() != nullptr) {
    // The dump writes the module as bytes, so the copy is only paid while dumping.
    ShaderModuleDescriptor descriptor = {};
    descriptor.format = ShaderCodeFormat::SPIRV;
    descriptor.stage = stage;
    descriptor.binaryData.resize(words.size() * sizeof(uint32_t));
    std::memcpy(descriptor.binaryData.data(), words.data(), descriptor.binaryData.size());
    descriptor.uniformSlots = uniformSlots;
    DumpShaderModule(descriptor);
  }
  auto module = gpu->makeResource<VulkanShaderModule>(gpu, words, uniformSlots);
  if (module->vulkanShaderModule() == VK_NULL_HANDLE) {
    return nullptr;
  }
  return module;
}

VulkanShaderModule::VulkanShaderModule(VulkanGPU* gpu, const ShaderModuleDescriptor& descriptor)
    : UniformSlotShaderModule({}) {
  if (descriptor.format != ShaderCodeFormat::SPIRV) {
    LOGE(
        "VulkanShaderModule received a format other than SPIR-V, which the Vulkan backend cannot "
        "load. ShaderModuleDescriptor::format defaults to GLSL: set it to SPIR-V, or translate "
        "the GLSL offline with shader_program_tool Effect.vert Effect.frag --targets vulkan");
    return;
  }
  if (descriptor.binaryData.empty() || descriptor.binaryData.size() % sizeof(uint32_t) != 0) {
    LOGE("VulkanShaderModule: SPIR-V binary is empty or not a multiple of 4 bytes.");
    return;
  }
  // The binary arrives as bytes, so copy it into word storage: reading the byte vector through a
  // uint32_t pointer would alias uint8_t objects as uint32_t, which the language does not define.
  std::vector<uint32_t> words(descriptor.binaryData.size() / sizeof(uint32_t));
  std::memcpy(words.data(), descriptor.binaryData.data(), descriptor.binaryData.size());
  createFromWords(gpu, words, descriptor.uniformSlots);
}

VulkanShaderModule::VulkanShaderModule(VulkanGPU* gpu, const std::vector<uint32_t>& words,
                                       const std::map<std::string, unsigned>& uniformSlots)
    : UniformSlotShaderModule({}) {
  createFromWords(gpu, words, uniformSlots);
}

void VulkanShaderModule::createFromWords(VulkanGPU* gpu, const std::vector<uint32_t>& words,
                                         const std::map<std::string, unsigned>& uniformSlots) {
  if (words.size() < 5 || words[0] != SPIRV_MAGIC_NUMBER || words[4] != 0) {
    LOGE("VulkanShaderModule: the binary is not a SPIR-V module (bad magic number or schema).");
    return;
  }
  // Precompiled SPIR-V carries no parseable GLSL for the runtime slot collection, so the baked
  // block bindings arrive through the caller (filled by the pipeline creator from the offline
  // templates' declared bindings).
  setUniformSlots(uniformSlots);
  VkShaderModuleCreateInfo createInfo = {};
  createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  createInfo.codeSize = words.size() * sizeof(uint32_t);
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
