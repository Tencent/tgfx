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
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <string>
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

/// Returns the dump directory named by TGFX_DUMP_SHADERS, or null when the shader dump is off
/// (the default). The environment is read once so the enabled state stays stable per process.
const char* ShaderDumpDirectory();

/// Writes one stage's final source text into the dump directory as
/// "<backend>_<index>_<stage>.<extension>". Does nothing when the dump is off; a write failure
/// logs and continues, because diagnostics must never fail the render.
void DumpShaderStage(const char* backend, ShaderStage stage, const char* extension,
                     const std::string& text);

/// Writes one binary artifact (the linked SPIR-V module) as "<backend>_<index>.<extension>".
void DumpShaderBinary(const char* backend, const char* extension, const void* data, size_t size);

}  // namespace tgfx
