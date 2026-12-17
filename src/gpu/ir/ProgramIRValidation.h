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
/// fragment stage stores its color output, a varying that is read is stored, and no declaration
/// carries a type the backends do not all spell or lay out alike.
/// @param program The program to check.
/// @param error   Receives the first reason the program fails; cleared when it passes.
/// @return Whether the program satisfies the contract.
bool ValidateProgramIR(const ProgramIR& program, std::string* error);

/// Checks one stage of a program that carries that stage alone. The runtime GLSL front end builds
/// one program per stage, so the cross-stage rule (a varying that is read is stored by the vertex
/// stage) is left to the pipeline that sees both modules; every other rule still applies.
/// @param program The program to check.
/// @param which   The stage the program carries.
/// @param error   Receives the first reason the program fails; cleared when it passes.
/// @return Whether the stage satisfies the contract.
bool ValidateProgramIRStage(const ProgramIR& program, ShaderStage which, std::string* error);

/// Checks the one control-flow rule WGSL adds: an implicit-lod texture read must not be created
/// inside a branch, because the language refuses to compile it there. A loop stays uniform when
/// its bounds are constants or uniforms, which is what every loop header carries, so only a branch
/// counts. An operator call that passes a sampler counts as a read: its module may sample, and the
/// IR does not record what a module body does.
/// @param program The program to check.
/// @param error   Receives the first reason the program fails; cleared when it passes.
/// @return Whether every texture read sits outside a branch.
bool ValidateUniformControlFlow(const ProgramIR& program, std::string* error);

}  // namespace tgfx
