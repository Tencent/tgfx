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

#include "WebGPUShaderModule.h"
#include "WebGPUGPU.h"
#include "core/utils/Log.h"

namespace tgfx {

#if (DEBUG || TGFX_SHADER_DUMP) && !defined(NO_LOG)
// Compilation can finish after the module wrapper has been destroyed.
template <ShaderStage Stage>
static void LogCompilationInfo(WGPUCompilationInfoRequestStatus status,
                               const WGPUCompilationInfo* info, void*) {
  const char* stage = Stage == ShaderStage::Vertex ? "vertex" : "fragment";
  if (status != WGPUCompilationInfoRequestStatus_Success || info == nullptr) {
    LOGE("[WebGPU][%s] Compilation info unavailable (%d)", stage, static_cast<int>(status));
    return;
  }
  for (size_t i = 0; i < info->messageCount; ++i) {
    const auto& message = info->messages[i];
    if (message.type == WGPUCompilationMessageType_Error) {
      LOGE("[WebGPU][%s] %llu:%llu %s", stage, static_cast<unsigned long long>(message.lineNum),
           static_cast<unsigned long long>(message.linePos),
           message.message ? message.message : "");
    }
  }
}
#endif

std::shared_ptr<WebGPUShaderModule> WebGPUShaderModule::Make(
    WebGPUGPU* gpu, const ShaderModuleDescriptor& descriptor) {
  if (gpu == nullptr) {
    return nullptr;
  }
  auto module = gpu->makeResource<WebGPUShaderModule>(gpu, descriptor);
  if (module->webgpuShaderModule() == nullptr) {
    return nullptr;
  }
  return module;
}

WebGPUShaderModule::WebGPUShaderModule(WebGPUGPU* gpu, const ShaderModuleDescriptor& descriptor)
    : UniformSlotShaderModule({}), _stage(descriptor.stage) {
  if (descriptor.format != ShaderCodeFormat::WGSL) {
    LOGE(
        "WebGPUShaderModule received a format other than WGSL, which the WebGPU backend cannot "
        "compile. ShaderModuleDescriptor::format defaults to GLSL: set it to WGSL, or translate "
        "the GLSL offline with shader_program_tool Effect.vert Effect.frag --targets webgpu");
    return;
  }
  if (descriptor.code.empty()) {
    LOGE("WebGPUShaderModule: WGSL source is empty");
    return;
  }
  // Precompiled WGSL text path: the artifacts carry no parseable GLSL, so the baked block
  // bindings arrive via the descriptor.
  setUniformSlots(descriptor.uniformSlots);
  WGPUShaderModuleWGSLDescriptor wgslDescriptor = {};
  wgslDescriptor.chain.sType = WGPUSType_ShaderModuleWGSLDescriptor;
  wgslDescriptor.code = descriptor.code.c_str();
  WGPUShaderModuleDescriptor moduleDesc = {};
  moduleDesc.nextInChain = &wgslDescriptor.chain;
  shaderModule = wgpuDeviceCreateShaderModule(gpu->device(), &moduleDesc);
  if (shaderModule == nullptr) {
    LOGE("WebGPUShaderModule: WGSL module creation failed");
    return;
  }
#if (DEBUG || TGFX_SHADER_DUMP) && !defined(NO_LOG)
  auto callback = _stage == ShaderStage::Vertex ? LogCompilationInfo<ShaderStage::Vertex>
                                                : LogCompilationInfo<ShaderStage::Fragment>;
  wgpuShaderModuleGetCompilationInfo(shaderModule, callback, nullptr);
#endif
}

void WebGPUShaderModule::onRelease(WebGPUGPU*) {
  if (shaderModule != nullptr) {
    wgpuShaderModuleRelease(shaderModule);
    shaderModule = nullptr;
  }
}

}  // namespace tgfx
