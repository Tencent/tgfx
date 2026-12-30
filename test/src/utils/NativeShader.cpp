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

#include "utils/NativeShader.h"
#include <string>
#include "gpu/ShaderCaps.h"

namespace tgfx {

std::string GLSLPrologueText(const char* versionDecl, bool usesPrecisionModifiers,
                             const char* precisionQualifier, const char* desktopVersion) {
  std::string prologue = std::string(versionDecl) + "\n";
  if (usesPrecisionModifiers) {
    prologue += precisionQualifier;
    prologue += "\n";
  } else if (desktopVersion != nullptr) {
    // The runtime's own shaders bind attributes by name, so the caps' desktop directive is enough
    // for them; a test body that declares an explicit location asks for a higher one.
    prologue = std::string(desktopVersion) + "\n";
  }
  return prologue + "\n";
}

std::string GLSLPrologue(GPU* gpu, const char* desktopVersion) {
  // The prologue is GLSL only: a caller on another backend would compile a body with no #version,
  // so it gets an empty string instead of a directive its language cannot use.
  if (gpu == nullptr || gpu->info()->backend != Backend::OpenGL) {
    return {};
  }
  // ShaderCaps is the runtime's authority for both lines: reading it here keeps the tests from
  // carrying a second pair of directives that could drift from what the printers emit.
  const ShaderCaps caps(gpu);
  return GLSLPrologueText(caps.versionDeclString.c_str(), caps.usesPrecisionModifiers,
                          caps.precisionQualifier(), desktopVersion);
}

namespace {

bool FillNativeShaderDescriptor(GPU* gpu, ShaderStage stage, const NativeShaderStage& source,
                                ShaderModuleDescriptor* desc) {
  if (gpu == nullptr || desc == nullptr) {
    return false;
  }
  desc->stage = stage;
  desc->uniformSlots = source.uniformSlots;
  switch (gpu->info()->backend) {
    case Backend::OpenGL: {
      if (source.glsl == nullptr) {
        return false;
      }
      desc->format = ShaderCodeFormat::GLSL;
      desc->code = GLSLPrologue(gpu) + std::string(source.glsl);
      return true;
    }
    case Backend::Metal:
      if (source.msl == nullptr) {
        return false;
      }
      desc->format = ShaderCodeFormat::MSL;
      desc->code = source.msl;
      return true;
    case Backend::Vulkan:
      if (source.spirv == nullptr || source.spirvLength == 0) {
        return false;
      }
      desc->format = ShaderCodeFormat::SPIRV;
      desc->binaryData.assign(
          reinterpret_cast<const uint8_t*>(source.spirv),
          reinterpret_cast<const uint8_t*>(source.spirv) + source.spirvLength * sizeof(uint32_t));
      return true;
    case Backend::WebGPU:
      if (source.wgsl == nullptr) {
        return false;
      }
      desc->format = ShaderCodeFormat::WGSL;
      desc->code = source.wgsl;
      return true;
    case Backend::D3D12:
      if (source.hlsl == nullptr) {
        return false;
      }
      desc->format = ShaderCodeFormat::HLSL;
      desc->code = source.hlsl;
      return true;
    default:
      return false;
  }
}

}  // namespace

bool CreateNativeShaderModules(GPU* gpu, const NativeShaderStage& vertexSource,
                               const NativeShaderStage& fragmentSource,
                               std::shared_ptr<ShaderModule>* vertexModule,
                               std::shared_ptr<ShaderModule>* fragmentModule) {
  ShaderModuleDescriptor vertexDesc = {};
  if (!FillNativeShaderDescriptor(gpu, ShaderStage::Vertex, vertexSource, &vertexDesc)) {
    return false;
  }
  auto vertex = gpu->createShaderModule(vertexDesc);
  if (vertex == nullptr) {
    return false;
  }
  ShaderModuleDescriptor fragmentDesc = {};
  if (!FillNativeShaderDescriptor(gpu, ShaderStage::Fragment, fragmentSource, &fragmentDesc)) {
    return false;
  }
  auto fragment = gpu->createShaderModule(fragmentDesc);
  if (fragment == nullptr) {
    return false;
  }
  *vertexModule = std::move(vertex);
  *fragmentModule = std::move(fragment);
  return true;
}

}  // namespace tgfx
