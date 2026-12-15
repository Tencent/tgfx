/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions and
//  limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "compile/OperatorABI.h"
#include "gpu/SLType.h"

namespace tgfx {

/// One operator parameter as the manifest declares it.
struct OperatorModuleParam {
  SLType type = SLType::Void;
  bool isArray = false;
  uint32_t arrayCount = 0;
};

/**
 * Fails when a module does not have the shape the runtime linker reads: every opcode must be one
 * the generated table accepts, the module must carry exactly one function, and it must carry no
 * entry point. The bundle then never ships a module a draw would refuse.
 * @param words  The module to check.
 * @param error  Receives the failure reason.
 * @return       True when the module parses and has the shape a library module needs.
 */
bool CheckLinkableModule(const std::vector<uint32_t>& words, std::string* error);

/**
 * Reflects one exported function's compiled parameter types, in call order, in the operator
 * table's vocabulary. The build compares the result with the table row, so a signature drift
 * between the GLSL source and the table fails the build instead of the runtime link.
 */
std::vector<OperatorABIType> ReflectFunctionSignature(const std::vector<uint32_t>& words,
                                                      const char* functionName, std::string* error);

/// The compact ABI spelling of one declared parameter; Unknown when it has none.
OperatorABIType AbiOf(const OperatorModuleParam& param);
OperatorABIType AbiOf(SLType type);

/// Whether the compiled function type matches the declared parameters one for one. This is the
/// only check that compares a compiled artifact with the table the runtime builds its calls from.
bool MatchesDeclaredAbi(const std::vector<OperatorModuleParam>& declared,
                        const std::vector<OperatorABIType>& reflected);

/// The diagnostic spelling of an ABI parameter list ("vec4, float, sampled image").
std::string DescribeAbi(const std::vector<OperatorABIType>& types);
std::string DescribeAbi(const std::vector<OperatorModuleParam>& params);

}  // namespace tgfx
