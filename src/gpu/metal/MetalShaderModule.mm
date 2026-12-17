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

#include "MetalShaderModule.h"
#include <string>
#include "MetalGPU.h"
#include "core/utils/Log.h"
#include "gpu/RuntimeGlslTranslation.h"

namespace tgfx {

std::shared_ptr<MetalShaderModule> MetalShaderModule::Make(
    MetalGPU* gpu, const ShaderModuleDescriptor& descriptor) {
  if (!gpu) {
    return nullptr;
  }

  auto module = gpu->makeResource<MetalShaderModule>(gpu, descriptor);
  if (module->metalLibrary() == nil) {
    return nullptr;
  }
  return module;
}

MetalShaderModule::MetalShaderModule(MetalGPU* gpu, const ShaderModuleDescriptor& descriptor)
    : UniformSlotShaderModule({}), _stage(descriptor.stage) {
  // A GLSL stage is lowered through the runtime front end into the MSL source this backend
  // compiles, so the descriptor below reads as the native one from here on.
  ShaderModuleDescriptor native = descriptor;
  if (descriptor.format == ShaderCodeFormat::GLSL) {
    RuntimeGlslStage lowered = {};
    std::string loweringError = {};
    if (!TranslateRuntimeGlslStage(descriptor.code, descriptor.stage, ShaderCodeFormat::MSL,
                                   &lowered, &loweringError)) {
      LOGE("MetalShaderModule: the GLSL stage could not be lowered: %s", loweringError.c_str());
      return;
    }
    native.format = ShaderCodeFormat::MSL;
    native.code = std::move(lowered.text);
    native.uniformSlots = std::move(lowered.uniformSlots);
    setVaryings(lowered.interface.varyings);
  }
  // Precompiled artifacts and native formats carry no parseable GLSL for the runtime slot
  // collection to scan, so the block bindings arrive via the descriptor.
  setUniformSlots(native.uniformSlots);
  // The pipeline's sample mask is a shader output, so only a source that declares it can honor
  // one. A precompiled library carries no source to inspect, so its creator states whether the
  // function writes the output: assuming it does would let a library without the output draw with
  // every sample enabled. The MSL text route keeps the token match; the printer always declares
  // the member.
  sampleMaskOutput = native.format == ShaderCodeFormat::METALLIB
                         ? native.sampleMaskOutput
                         : native.code.find("[[sample_mask]]") != std::string::npos;
  NSError* error = nil;
  switch (native.format) {
    case ShaderCodeFormat::METALLIB: {
      // Precompiled metallib: load directly without compilation.
      if (native.binaryData.empty()) {
        LOGE("MetalShaderModule: precompiled metallib is empty");
        return;
      }
      dispatch_data_t data =
          dispatch_data_create(native.binaryData.data(), native.binaryData.size(),
                               dispatch_get_global_queue(0, 0), DISPATCH_DATA_DESTRUCTOR_DEFAULT);
      library = [gpu->device() newLibraryWithData:data error:&error];
      dispatch_release(data);
      break;
    }
    case ShaderCodeFormat::MSL: {
      if (native.code.empty()) {
        LOGE("MetalShaderModule: MSL source is empty");
        return;
      }
      NSString* source = [NSString stringWithUTF8String:native.code.c_str()];
      library = [gpu->device() newLibraryWithSource:source options:nil error:&error];
      break;
    }
    default:
      LOGE("MetalShaderModule: unsupported shader format for the Metal backend");
      return;
  }
  if (!library) {
    LOGE("MetalShaderModule: library creation failed: %s",
         error != nil ? error.localizedDescription.UTF8String : "unknown error");
  }
}

void MetalShaderModule::onRelease(MetalGPU*) {
  if (library != nil) {
    [library release];
    library = nil;
  }
}

}  // namespace tgfx
