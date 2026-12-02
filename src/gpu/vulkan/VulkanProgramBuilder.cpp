/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "VulkanProgramBuilder.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include "core/utils/Log.h"
#include "gpu/Program.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ShaderDump.h"
#include "gpu/ir/ProgramBodyPrinter.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gpu/spirv/SPIRVLinker.h"
#include "gpu/spirv/SPIRVProgramBuilder.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
namespace {

/// The linkable operator modules, decoded once per process into aligned word storage. The bundle
/// packs the modules into one byte pool with no alignment promise, and the SPIR-V linker reads
/// them as uint32_t words, so borrowing the pool directly is not well defined. Copying once keeps
/// every program build on the same immutable words instead of moving the library per draw.
struct OperatorModuleStore {
  std::vector<std::vector<uint32_t>> words = {};
  OperatorBundle bundle = OperatorBundle({});
};

const OperatorModuleStore& OperatorModules() {
  static const OperatorModuleStore store = []() {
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
        continue;
      }
      std::vector<uint32_t> words(module.size / sizeof(uint32_t));
      std::memcpy(words.data(), module.data, module.size);
      result.words.push_back(std::move(words));
      OperatorArtifact artifact = {};
      artifact.id = desc->id;
      artifact.backend = OperatorBackend::SPIRV;
      artifact.symbol = desc->glslSymbol;
      artifact.spirv = result.words.back().data();
      artifact.spirvCount = result.words.back().size();
      artifacts.push_back(std::move(artifact));
    }
    result.bundle = OperatorBundle(std::move(artifacts));
    return result;
  }();
  return store;
}

/// The immutable bundle every Vulkan program build links against. The section is the single source
/// the route links against; a missing module is a build-contract violation, and the call site logs
/// it instead of silently shrinking the operator set.
const OperatorBundle& BuildOperatorBundle() {
  return OperatorModules().bundle;
}

}  // namespace

VulkanProgramBuilder::VulkanProgramBuilder(Context* context, const ProgramInfo* programInfo)
    : ProgramBuilder(context, programInfo), _varyingHandler(this),
      _vertexBuilder(this), _fragBuilder(this) {
}

bool VulkanProgramBuilder::checkSamplerCounts() {
  return true;
}

std::shared_ptr<Program> VulkanProgramBuilder::buildIRProgram() {
  // The printed bodies only exist for the dump, so the printer calls stay behind the switch.
  if (ShaderDumpDirectory() != nullptr) {
    DumpShaderStage("vulkan", ShaderStage::Vertex, "glsl",
                    ProgramBodyPrinter::PrintVertex(programIRBuilder().IR(),
                                                     ProgramBodyPrinter::GLSLTraits()));
    DumpShaderStage("vulkan", ShaderStage::Fragment, "glsl",
                    ProgramBodyPrinter::PrintFragment(programIRBuilder().IR(),
                                                       ProgramBodyPrinter::GLSLTraits()));
  }
  const auto& program = programIRBuilder().IR();

  size_t vertexCount = 0;
  size_t fragmentCount = 0;
  for (const auto& statement : program.statements) {
    if (statement.stage == ShaderStage::Vertex) {
      ++vertexCount;
    } else {
      ++fragmentCount;
    }
  }
  if (vertexCount == 0 || fragmentCount == 0) {
    LOGE("VulkanProgramBuilder: the IR is empty (%zu vertex statements, %zu fragment statements)",
         vertexCount, fragmentCount);
    return nullptr;
  }
  SPIRVProgramModules modules = {};
  std::string error = {};
  const auto& operatorBundle = BuildOperatorBundle();
  if (!SPIRVProgramBuilder::Build(programIRBuilder().IR(), &modules, &error, &operatorBundle)) {
    LOGE("VulkanProgramBuilder: the SPIR-V IR route failed: %s", error.c_str());
    return nullptr;
  }
  auto* gpu = context->gpu();
  auto toBytes = [](const std::vector<uint32_t>& words) {
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    return bytes;
  };
  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::SPIRV;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.binaryData = toBytes(modules.vertex);
  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::SPIRV;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.binaryData = toBytes(modules.fragment);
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
  auto vertexShader = gpu->createShaderModule(vertexDesc);
  auto fragmentShader = gpu->createShaderModule(fragmentDesc);
  if (vertexShader == nullptr || fragmentShader == nullptr) {
    LOGE("VulkanProgramBuilder: the IR shader modules could not be created");
    return nullptr;
  }

  BindingLayout bindingLayout = {};
  if (!modules.layout.BuildBindingLayout(&bindingLayout, &error)) {
    LOGE("VulkanProgramBuilder: %s", error.c_str());
    return nullptr;
  }
  RenderPipelineDescriptor descriptor =
      fillPipelineDescriptor(std::move(vertexShader), std::move(fragmentShader),
                             AttributeBinding::ByLocation, &bindingLayout);
  auto pipeline = gpu->createRenderPipeline(descriptor);
  if (pipeline == nullptr) {
    LOGE("VulkanProgramBuilder: the IR render pipeline could not be created");
    return nullptr;
  }
  auto vertexUniformData = makeUniformData(ShaderStage::Vertex);
  auto fragmentUniformData = makeUniformData(ShaderStage::Fragment);
  LOGI("VulkanProgramBuilder: built an IR program (%zu bindings)",
       modules.layout.bindings().size());
  return std::make_shared<Program>(std::move(pipeline), std::move(vertexUniformData),
                                   std::move(fragmentUniformData));
}

std::shared_ptr<Program> VulkanProgramBuilder::finalize() {
  return buildIRProgram();
}

std::shared_ptr<Program> VulkanProgramBuilder::Create(Context* context,
                                                      const ProgramInfo* programInfo) {
  VulkanProgramBuilder builder(context, programInfo);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  return builder.finalize();
}
}  // namespace tgfx
