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
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {
class ProgramIRBuilder;

namespace glslfront {

/// Parses one GLSL ES 3.00 or desktop 1.50 stage and lowers it into the builder's IR for that
/// stage. The builder must be fresh: the front end declares the stage's interface (attributes,
/// varyings, uniform members and samplers) before it lowers main(), so a second stage of the same
/// program is built into its own builder and the two interfaces are paired when the pipeline is
/// created.
///
/// Returns false with a "line:column: message" diagnostic when the source uses a construct the IR
/// cannot carry. The builder is marked failed as well, so a caller that keeps going cannot emit a
/// half-built program.
bool BuildGlslStage(const std::string& source, ShaderStage stage, ProgramIRBuilder* builder,
                    std::string* error);

}  // namespace glslfront
}  // namespace tgfx
