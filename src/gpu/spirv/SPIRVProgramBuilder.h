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

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/operators/OperatorBundle.h"
#include "gpu/spirv/SPIRVInterfaceLayout.h"

namespace tgfx {

struct SPIRVProgramModules {
  std::vector<uint32_t> vertex = {};
  std::vector<uint32_t> fragment = {};
  SPIRVInterfaceLayout layout = {};
};

/// The SPIR-V counterpart of the text routes. It owns the two stage modules and the descriptor
/// binding contract shared by them.
/// The immutable operator bundle a SPIR-V program build links against, collected once from the
/// embedded shader library. An operator the offline build cannot export carries no module.
const OperatorBundle& SPIRVOperatorBundle();

class SPIRVProgramBuilder {
 public:
  static bool Build(const ProgramIR& vertexProgram, const ProgramIR& fragmentProgram,
                    SPIRVProgramModules* modules, std::string* error = nullptr,
                    const OperatorBundle* operatorBundle = nullptr);

  static bool Build(const ProgramIR& program, SPIRVProgramModules* modules,
                    std::string* error = nullptr, const OperatorBundle* operatorBundle = nullptr);
};

}  // namespace tgfx
