/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "compile/ShaderStage.h"

namespace tgfx {

/// Prepares #define-expanded template GLSL for the WGSL reader: runs the preprocessor and rewrites
/// combined image samplers into separated texture and sampler bindings (group 0; per sampler i in
/// declaration order: texture binding = 2+2i, sampler binding = 3+2i). Returns the rewritten Vulkan
/// GLSL text and sets error on failure.
std::string PrepareWgslSource(const std::string& source, ShaderStageType stage, std::string* error);

/// Translates canonical SPIR-V to WGSL via tint. The reader options mirror
/// WebGPUShaderModule::compileShader so the AOT and JIT paths produce equivalent WGSL from the same
/// shader sources. Returns the WGSL text and sets error on failure.
std::string TranslateToWGSL(const std::vector<uint32_t>& spirv, std::string* error);

}  // namespace tgfx
