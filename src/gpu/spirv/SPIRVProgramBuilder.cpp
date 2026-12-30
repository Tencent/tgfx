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

bool SPIRVProgramBuilder::Build(const ProgramIR& program, SPIRVProgramModules* modules,
                                std::string* error, const OperatorBundle* operatorBundle) {
  if (modules == nullptr) {
    return Fail(error, "the SPIR-V program modules are null");
  }
  modules->layout = {};
  modules->fragment.clear();
  modules->vertex = SPIRVShaderBuilder::Build(program, ShaderStage::Vertex, error, operatorBundle);
  if (modules->vertex.empty()) {
    return false;
  }
  modules->fragment =
      SPIRVShaderBuilder::Build(program, ShaderStage::Fragment, error, operatorBundle);
  return !modules->fragment.empty() &&
         BuildSPIRVInterfaceLayout(program.interface, modules->layout, error);
}

}  // namespace tgfx
