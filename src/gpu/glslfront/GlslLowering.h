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
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include "gpu/glslfront/GlslAst.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {
class ProgramIRBuilder;

namespace glslfront {

/// Declares the stage's interface and lowers its main() into the builder's IR for that stage.
///
/// The front end lowers the subset a RuntimeEffect shader is written in: declarations, arithmetic,
/// component selection, constructors, texture reads, branches, counted loops, discards and user
/// functions. A construct the IR cannot carry is refused with the source position the author wrote
/// and a suggestion, never by silently dropping it.
///
/// The interface rules follow the runtime translator this front end replaces: vertex attributes
/// keep their declaration order, varyings are located by sorted name so both stages pair up
/// without knowing each other's order, and uniform members and samplers take their bindings in
/// declaration order.
bool LowerStage(const Module& module, ShaderStage stage, ProgramIRBuilder* builder,
                std::string* error);

}  // namespace glslfront
}  // namespace tgfx
