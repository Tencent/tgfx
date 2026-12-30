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
#include "SPIRVInterfaceLayout.h"
#include "SPIRVShaderBuilder.h"

namespace tgfx {
namespace {

bool BuildStage(const ProgramIR& program, ShaderStage stage, std::vector<uint32_t>* words,
                std::string* error, const OperatorBundle* operatorBundle) {
  SPIRVShaderBuilder builder(stage);
  builder.SetOperatorBundle(operatorBundle);
  if (!builder.Begin(error) || !builder.EmitStage(program, stage, error)) {
    return false;
  }
  *words = builder.Finish(error);
  return !words->empty();
}

}  // namespace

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
      !BuildSPIRVInterfaceLayout(program.interface, modules->layout, error)) {
    return false;
  }
  return true;
}

}  // namespace tgfx
