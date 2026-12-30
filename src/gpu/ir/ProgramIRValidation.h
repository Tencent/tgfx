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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// Checks a program against the contract every consumer relies on: each operand is an interface
/// value or is defined by a node that precedes it, a value is read only while the block that
/// defines it is open or by the node that closes it, every node's shape matches its kind, the
/// outputs of each nonempty stage and all consumed varyings are written unconditionally, and
/// no declaration carries a type the backends do not all spell or lay out alike.
/// @param program The program to check.
/// @param error   Receives the first reason the program fails; cleared when it passes.
/// @return Whether the program satisfies the contract.
bool ValidateProgramIR(const ProgramIR& program, std::string* error);

/// After structural validation, verify uniform execution of implicit texture reads and
/// derivatives. Loop back edges and divergent exits can affect earlier reads on later iterations.
/// @param program The program to check.
/// @param error   Receives the first reason the program fails; cleared when it passes.
/// @return Whether every texture read sits in uniform control flow.
bool ValidateUniformControlFlow(const ProgramIR& program, std::string* error);

}  // namespace tgfx
