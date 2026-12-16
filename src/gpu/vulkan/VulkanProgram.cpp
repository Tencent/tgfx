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

#include <cstring>
#include "core/utils/Log.h"
#include "gpu/Program.h"
#include "gpu/ProgramAssembler.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderDump.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gpu/spirv/SPIRVLinker.h"
#include "gpu/spirv/SPIRVProgramBuilder.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
namespace {

/// The linkable operator modules, read in place from the bundle. The writer keeps every module on a
/// four-byte boundary and the embedded array is declared alignas(4), so the bytes already are the
/// uint32_t words the SPIR-V linker reads. Borrowing them keeps one copy of the SPIR-V section in
/// the image instead of a second one on the heap for the process lifetime.
struct OperatorModuleStore {
  OperatorBundle bundle = OperatorBundle({});
  /// The operators the manifest declares but the bundle carries no module for: the ones the offline
  /// build cannot export (an array parameter, an OpenGL-only sampler). Lowering a call to one of
  /// them fails, so the list is reported once here instead of leaving the gap invisible until the
  /// first draw that reaches it.
  std::vector<const char*> missing = {};
};

OperatorModuleStore CollectOperatorModules() {
  OperatorModuleStore result = {};
  std::vector<OperatorArtifact> artifacts = {};
  const auto& bundle = ShaderLibraryBundle::Get();
  for (size_t index = 0; index < OperatorCount(); ++index) {
    const auto* desc = OperatorAt(index);
    if (desc == nullptr || desc->glslSymbol == nullptr) {
      continue;
    }
    const auto module = bundle.findOperatorModule(desc->id);
    if (module.data == nullptr || module.size % sizeof(uint32_t) != 0) {
      result.missing.push_back(desc->debugName);
      continue;
    }
    // The loader already refused a bundle whose modules are not word aligned, and the embedded
    // array is alignas(4), so the module is read in place as the linker's word form.
    DEBUG_ASSERT(reinterpret_cast<uintptr_t>(module.data) % sizeof(uint32_t) == 0);
    OperatorArtifact artifact = {};
    artifact.id = desc->id;
    artifact.spirv = reinterpret_cast<const uint32_t*>(module.data);
    artifact.spirvCount = module.size / sizeof(uint32_t);
    artifacts.push_back(std::move(artifact));
  }
  result.bundle = OperatorBundle(std::move(artifacts));
  if (!result.missing.empty()) {
    std::string names = {};
    for (const auto* name : result.missing) {
      if (!names.empty()) {
        names += ", ";
      }
      names += name != nullptr ? name : "?";
    }
    LOGE("VulkanProgram: %zu operators carry no SPIR-V module and cannot be linked: %s",
         result.missing.size(), names.c_str());
  }
  return result;
}

const OperatorModuleStore& OperatorModules() {
  static const OperatorModuleStore store = CollectOperatorModules();
  return store;
}

/// The immutable bundle every Vulkan program build links against. An operator the offline build
/// cannot export carries no module: the list is reported once by OperatorModules(), and a program
/// that calls one fails while its call is lowered instead of drawing without the operator.
const OperatorBundle& BuildOperatorBundle() {
  return OperatorModules().bundle;
}

std::vector<uint8_t> ToBytes(const std::vector<uint32_t>& words) {
  std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
  std::memcpy(bytes.data(), words.data(), bytes.size());
  return bytes;
}

}  // namespace

std::shared_ptr<Program> ProgramBuilder::finalizeVulkanIR() {
  // The printed bodies only exist for the dump, so the printer calls stay behind the switch.
  if (ShaderDump::ShaderDirectory() != nullptr) {
    std::string vertexBody = {};
    std::string fragmentBody = {};
    std::string printError = {};
    if (ProgramBodyPrinter::Print(programIRBuilder().IR(),
                                  GLSLPrinter::Dialect(*context->shaderCaps()), &vertexBody,
                                  &fragmentBody, &printError)) {
      // The notes lead the fragment body here too: the Vulkan dump names the operators it links,
      // exactly as the text route's dump does.
      const auto notes = CollectOperatorNotes(programIRBuilder().IR());
      if (!notes.empty()) {
        fragmentBody = notes + fragmentBody;
      }
      static const DumpIdentity NO_IDENTITY = {};
      const DumpIdentity& identity = dumpIdentity != nullptr ? *dumpIdentity : NO_IDENTITY;
      ShaderDump::DumpShader(identity, "vulkan", ShaderStage::Vertex, "glsl", vertexBody.data(),
                             vertexBody.size(), true);
      ShaderDump::DumpShader(identity, "vulkan", ShaderStage::Fragment, "glsl", fragmentBody.data(),
                             fragmentBody.size(), true);
    } else {
      LOGE("VulkanProgram: the dump bodies cannot be printed: %s", printError.c_str());
    }
  }
  const auto& program = programIRBuilder().IR();

  const auto vertexCount = program.vertex.nodes.size();
  const auto fragmentCount = program.fragment.nodes.size();
  if (vertexCount == 0 || fragmentCount == 0) {
    LOGE("VulkanProgram: the IR is empty (%zu vertex nodes, %zu fragment nodes)", vertexCount,
         fragmentCount);
    return nullptr;
  }
  SPIRVProgramModules modules = {};
  std::string error = {};
  const auto& operatorBundle = BuildOperatorBundle();
  if (!SPIRVProgramBuilder::Build(program, &modules, &error, &operatorBundle)) {
    LOGE("VulkanProgram: the SPIR-V IR route failed: %s", error.c_str());
    return nullptr;
  }
  auto* gpu = context->gpu();
  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::SPIRV;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.binaryData = ToBytes(modules.vertex);
  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::SPIRV;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.binaryData = ToBytes(modules.fragment);
  for (const auto& binding : modules.layout.bindings()) {
    if (binding.type != SLType::Void) {
      continue;
    }
    if (binding.stage == ShaderStage::Vertex) {
      vertexDesc.uniformSlots[binding.name] = binding.binding;
    } else {
      fragmentDesc.uniformSlots[binding.name] = binding.binding;
    }
  }
  std::shared_ptr<ShaderModule> vertexShader = nullptr;
  std::shared_ptr<ShaderModule> fragmentShader = nullptr;
  {
    DumpIdentityScope identityScope(dumpIdentity.get());
    vertexShader = gpu->createShaderModule(vertexDesc);
    fragmentShader = gpu->createShaderModule(fragmentDesc);
  }
  if (vertexShader == nullptr || fragmentShader == nullptr) {
    LOGE("VulkanProgram: the IR shader modules could not be created");
    return nullptr;
  }

  BindingLayout bindingLayout = {};
  if (!modules.layout.BuildBindingLayout(&bindingLayout, &error)) {
    LOGE("VulkanProgram: %s", error.c_str());
    return nullptr;
  }
  RenderPipelineDescriptor descriptor =
      fillPipelineDescriptor(std::move(vertexShader), std::move(fragmentShader),
                             AttributeBinding::ByLocation, &bindingLayout);
  auto pipeline = gpu->createRenderPipeline(descriptor);
  if (pipeline == nullptr) {
    LOGE("VulkanProgram: the IR render pipeline could not be created");
    return nullptr;
  }
  auto vertexUniformData = makeUniformData(ShaderStage::Vertex);
  auto fragmentUniformData = makeUniformData(ShaderStage::Fragment);
  LOGI("VulkanProgram: built an IR program (%zu bindings)", modules.layout.bindings().size());
  return std::make_shared<Program>(std::move(pipeline), std::move(vertexUniformData),
                                   std::move(fragmentUniformData));
}

}  // namespace tgfx
