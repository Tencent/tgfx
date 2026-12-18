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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include "gpu/ir/ProgramIR.h"
#include "gpu/printers/TextDialect.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

/// The Metal function constant index that carries MultisampleDescriptor::mask into a fragment
/// shader. Every tgfx fragment shader declares `constant uint tgfxSampleMask
/// [[function_constant(SampleMaskFunctionConstantIndex)]]` and writes it to its sample_mask output.
inline constexpr uint32_t SampleMaskFunctionConstantIndex = 1024;

/// The Metal shell: the interface lives in structs (a uniform constant, a stage input, a stage
/// output), the entry point copies the members into plain locals the operator library takes, and
/// the destination color rides a dedicated color attachment input.
class MSLPrinter {
 public:
  /// The MSL dialect, the same for every device.
  static const TextDialect& Dialect();

  /// Prints the complete source of one stage around its body.
  static std::string PrintStage(const TextDialect& dialect, const StageShellInputs& inputs);
};

}  // namespace tgfx
