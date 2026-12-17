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
#include "gpu/RuntimeGlslTranslation.h"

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
    : UniformSlotShaderModule({}) {
  VkShaderModuleCreateInfo createInfo = {};
  createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;

  // A GLSL stage is lowered through the runtime front end into the SPIR-V module this backend
  // loads, so the descriptor below reads as the native one from here on.
  ShaderModuleDescriptor native = descriptor;
  if (descriptor.format == ShaderCodeFormat::GLSL) {
    RuntimeGlslStage lowered = {};
    std::string loweringError = {};
    if (!TranslateRuntimeGlslStage(descriptor.code, descriptor.stage, ShaderCodeFormat::SPIRV,
                                   &lowered, &loweringError)) {
      LOGE("VulkanShaderModule: the GLSL stage could not be lowered: %s", loweringError.c_str());
      return;
    }
    native.format = ShaderCodeFormat::SPIRV;
    native.binaryData.resize(lowered.words.size() * sizeof(uint32_t));
    std::memcpy(native.binaryData.data(), lowered.words.data(), native.binaryData.size());
    native.uniformSlots = std::move(lowered.uniformSlots);
    setVaryings(lowered.interface.varyings);
  }

  if (native.format != ShaderCodeFormat::SPIRV) {
    LOGE(
        "VulkanShaderModule: unsupported shader format; the Vulkan backend only accepts SPIR-V "
        "binaries (compile GLSL offline with glslc).");
    return;
  }
  if (native.binaryData.empty() || native.binaryData.size() % sizeof(uint32_t) != 0) {
    LOGE("VulkanShaderModule: SPIR-V binary is empty or not a multiple of 4 bytes.");
    return;
  }
  // The binary arrives as bytes, so copy it into word storage: reading the byte vector through a
  // uint32_t pointer would alias uint8_t objects as uint32_t, which the language does not define.
  std::vector<uint32_t> words(native.binaryData.size() / sizeof(uint32_t));
  std::memcpy(words.data(), native.binaryData.data(), native.binaryData.size());
  if (words.size() < 5 || words[0] != SPIRV_MAGIC_NUMBER || words[4] != 0) {
    LOGE("VulkanShaderModule: the binary is not a SPIR-V module (bad magic number or schema).");
    return;
  }
  // Precompiled SPIR-V carries no parseable GLSL for the runtime slot collection, so the baked
  // block bindings arrive via the descriptor (filled by the pipeline creator from the offline
  // templates' declared bindings).
  setUniformSlots(native.uniformSlots);
  createInfo.codeSize = native.binaryData.size();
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
