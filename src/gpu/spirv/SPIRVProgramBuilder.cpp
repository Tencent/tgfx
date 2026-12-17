/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "SPIRVProgramBuilder.h"
#include "SPIRVShaderBuilder.h"
#include "gpu/ir/OperatorManifest.h"
#include "gpu/shaders/ShaderLibraryBundle.h"

namespace tgfx {
namespace {

bool BuildStage(const ProgramIR& program, ShaderStage stage, std::vector<uint32_t>* words,
                std::string* error, const OperatorBundle* operatorBundle) {
  SPIRVVertexShaderBuilder vertexBuilder = {};
  SPIRVFragmentShaderBuilder fragmentBuilder = {};
  SPIRVShaderBuilder* builder = stage == ShaderStage::Vertex
                                    ? static_cast<SPIRVShaderBuilder*>(&vertexBuilder)
                                    : static_cast<SPIRVShaderBuilder*>(&fragmentBuilder);
  builder->SetOperatorBundle(operatorBundle);
  if (!builder->Begin(error) || !builder->EmitStage(program, stage, error)) {
    return false;
  }
  *words = builder->Finish(error);
  return !words->empty();
}

}  // namespace

bool SPIRVProgramBuilder::Build(const ProgramIR& vertexProgram, const ProgramIR& fragmentProgram,
                                SPIRVProgramModules* modules, std::string* error,
                                const OperatorBundle* operatorBundle) {
  if (modules == nullptr) {
    return Fail(error, "the SPIR-V program modules are null");
  }
  modules->vertex.clear();
  modules->fragment.clear();
  modules->layout = {};
  if (!BuildStage(vertexProgram, ShaderStage::Vertex, &modules->vertex, error, operatorBundle) ||
      !BuildStage(fragmentProgram, ShaderStage::Fragment, &modules->fragment, error,
                  operatorBundle)) {
    return false;
  }
  SPIRVInterfaceLayout vertexLayout = {};
  SPIRVInterfaceLayout fragmentLayout = {};
  if (!vertexLayout.Build(vertexProgram.interface, error) ||
      !fragmentLayout.Build(fragmentProgram.interface, error) ||
      !modules->layout.Append(vertexLayout, error) ||
      !modules->layout.Append(fragmentLayout, error)) {
    return false;
  }
  return true;
}

bool SPIRVProgramBuilder::Build(const ProgramIR& program, SPIRVProgramModules* modules,
                                std::string* error, const OperatorBundle* operatorBundle) {
  if (modules == nullptr) {
    return Fail(error, "the SPIR-V program modules are null");
  }
  modules->vertex.clear();
  modules->fragment.clear();
  modules->layout = {};
  if (!BuildStage(program, ShaderStage::Vertex, &modules->vertex, error, operatorBundle) ||
      !BuildStage(program, ShaderStage::Fragment, &modules->fragment, error, operatorBundle) ||
      !modules->layout.Build(program.interface, error)) {
    return false;
  }
  return true;
}

const OperatorBundle& SPIRVOperatorBundle() {
  static const OperatorBundle bundle = [] {
    std::vector<OperatorArtifact> artifacts = {};
    const auto& library = ShaderLibraryBundle::Get();
    for (size_t index = 0; index < OperatorCount(); ++index) {
      const auto* desc = OperatorAt(index);
      if (desc == nullptr) {
        continue;
      }
      const auto module = library.findOperatorModule(desc->id);
      if (module.data == nullptr || module.size == 0 || module.size % sizeof(uint32_t) != 0) {
        continue;
      }
      OperatorArtifact artifact = {};
      artifact.id = desc->id;
      artifact.spirv = reinterpret_cast<const uint32_t*>(module.data);
      artifact.spirvCount = module.size / sizeof(uint32_t);
      artifacts.push_back(std::move(artifact));
    }
    return OperatorBundle(std::move(artifacts));
  }();
  return bundle;
}

}  // namespace tgfx
