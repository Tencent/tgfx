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
#include "compile/ShaderStage.h"

namespace tgfx {

/// Converts #define-expanded template GLSL to WGSL: preprocess into Vulkan GLSL with separated
/// texture/sampler bindings, compile to SPIR-V via shaderc, optimize, then translate to WGSL via
/// tint. Binding contract (must match WebGPURenderPipeline and the runtime JIT path in
/// WebGPUShaderModule): group 0; binding 0/1 = vertex/fragment uniform blocks; per sampler i
/// (declaration order): texture binding = 2+2i, sampler binding = 3+2i. Returns an empty string and
/// sets error on failure.
std::string CompileGLSLToWGSL(const std::string& source, ShaderStageType stage,
                              const std::string& shaderName, uint32_t variantIndex,
                              std::string* error);

}  // namespace tgfx
