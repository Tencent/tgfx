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
#include "gpu/RuntimeGlslTranslation.h"

namespace tgfx {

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
  // A GLSL stage is lowered through the runtime front end into the WGSL source this backend
  // compiles, so the descriptor below reads as the native one from here on.
  ShaderModuleDescriptor native = descriptor;
  if (descriptor.format == ShaderCodeFormat::GLSL) {
    RuntimeGlslStage lowered = {};
    std::string loweringError = {};
    if (!TranslateRuntimeGlslStage(descriptor.code, descriptor.stage, ShaderCodeFormat::WGSL,
                                   &lowered, &loweringError)) {
      LOGE("WebGPUShaderModule: the GLSL stage could not be lowered: %s", loweringError.c_str());
      return;
    }
    native.format = ShaderCodeFormat::WGSL;
    native.code = std::move(lowered.text);
    native.uniformSlots = std::move(lowered.uniformSlots);
    setVaryings(lowered.interface.varyings);
  }
  if (native.format != ShaderCodeFormat::WGSL) {
    LOGE(
        "WebGPUShaderModule: unsupported shader format; the WebGPU backend only accepts WGSL "
        "text.");
    return;
  }
  if (native.code.empty()) {
    LOGE("WebGPUShaderModule: WGSL source is empty");
    return;
  }
  // Precompiled WGSL text path: the artifacts carry no parseable GLSL, so the baked block
  // bindings arrive via the descriptor.
  setUniformSlots(native.uniformSlots);
  WGPUShaderModuleWGSLDescriptor wgslDescriptor = {};
  wgslDescriptor.chain.sType = WGPUSType_ShaderModuleWGSLDescriptor;
  wgslDescriptor.code = native.code.c_str();
  WGPUShaderModuleDescriptor moduleDesc = {};
  moduleDesc.nextInChain = &wgslDescriptor.chain;
  shaderModule = wgpuDeviceCreateShaderModule(gpu->device(), &moduleDesc);
  if (shaderModule == nullptr) {
    LOGE("WebGPUShaderModule: WGSL module creation failed");
  }
}

void WebGPUShaderModule::onRelease(WebGPUGPU*) {
  if (shaderModule != nullptr) {
    wgpuShaderModuleRelease(shaderModule);
    shaderModule = nullptr;
  }
}

}  // namespace tgfx
