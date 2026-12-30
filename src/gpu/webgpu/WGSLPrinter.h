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

#include <string>
#include "gpu/ir/ProgramIR.h"
#include "gpu/printers/TextDialect.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

/// The WGSL shell: the interface lives in structs and module-scope bindings, the entry point
/// copies the members into immutable locals, and the operator library embeds in both stages.
class WGSLPrinter {
 public:
  /// The WGSL dialect, the same for every device.
  static const TextDialect& Dialect();

  /// Prints the complete source of one stage around its body.
  static std::string PrintStage(const TextDialect& dialect, const StageShellInputs& inputs);
};

}  // namespace tgfx
