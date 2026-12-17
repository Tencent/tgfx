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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "gpu/ir/ProgramIR.h"
#include "tgfx/gpu/ShaderModule.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

/// The native payload one GLSL stage lowers to, with the interface facts the pipeline needs.
struct RuntimeGlslStage {
  /// The source text the driver compiles: MSL, HLSL or WGSL. Empty for a SPIR-V target.
  std::string text = {};
  /// The SPIR-V module, for the Vulkan backend. Empty for a text target.
  std::vector<uint32_t> words = {};
  /// The uniform block the stage declares, keyed by the name the shader spelled, mapped to the
  /// physical slot the module printed it under.
  std::map<std::string, unsigned> uniformSlots = {};
  /// The interface the stage declares, kept for the pipeline's cross-stage check.
  InterfaceIR interface = {};
};

/// Lowers one GLSL stage through the runtime front end into the payload `target` compiles: MSL,
/// HLSL or WGSL text, or a SPIR-V module. The result is cached per source, stage and target, so a
/// shader that is built twice pays the front end once.
/// @param source The GLSL source of one stage.
/// @param stage  The stage the source declares.
/// @param target The format the backend compiles.
/// @param out    Receives the payload and the interface facts.
/// @param error  Receives the reason the stage could not be lowered.
/// @return Whether the stage was lowered. A source outside the front end's subset is refused with
///         the position and the construct, never approximated.
bool TranslateRuntimeGlslStage(const std::string& source, ShaderStage stage,
                               ShaderCodeFormat target, RuntimeGlslStage* out, std::string* error);

}  // namespace tgfx
