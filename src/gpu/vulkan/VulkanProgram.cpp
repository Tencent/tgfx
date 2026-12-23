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

#include "core/utils/Log.h"
#include "gpu/Program.h"
#include "gpu/ProgramAssembler.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderDump.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gpu/spirv/SPIRVProgramBuilder.h"
#include "gpu/vulkan/VulkanGPU.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {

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
  const auto& operatorBundle = ShaderLibraryBundle::Get().operatorModules();
  if (!SPIRVProgramBuilder::Build(program, &modules, &error, &operatorBundle)) {
    LOGE("VulkanProgram: the SPIR-V IR route failed: %s", error.c_str());
    return nullptr;
  }
  auto* gpu = context->gpu();
  std::map<std::string, unsigned> vertexUniformSlots = {};
  std::map<std::string, unsigned> fragmentUniformSlots = {};
  for (const auto& binding : modules.layout.bindings()) {
    if (binding.type != SLType::Void) {
      continue;
    }
    if (binding.stage == ShaderStage::Vertex) {
      vertexUniformSlots[binding.name] = binding.binding;
    } else {
      fragmentUniformSlots[binding.name] = binding.binding;
    }
  }
  std::shared_ptr<ShaderModule> vertexShader = nullptr;
  std::shared_ptr<ShaderModule> fragmentShader = nullptr;
  {
    DumpIdentityScope identityScope(dumpIdentity.get());
    // The builder already owns the words, so the modules are created from them directly.
    auto* vulkanGPU = static_cast<VulkanGPU*>(gpu);
    vertexShader = vulkanGPU->createShaderModuleFromWords(ShaderStage::Vertex, modules.vertex,
                                                          vertexUniformSlots);
    fragmentShader = vulkanGPU->createShaderModuleFromWords(ShaderStage::Fragment, modules.fragment,
                                                            fragmentUniformSlots);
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
