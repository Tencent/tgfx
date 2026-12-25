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
class ShaderCaps;

/// The GLSL shell: the interface lives in globals (uniform block, samplers, in and out
/// variables) and the entry point is the plain `main`, so the stage shell adds no locals.
class GLSLPrinter {
 public:
  /// The GLSL dialect of a device: whether its block members carry a precision qualifier.
  static const TextDialect& Dialect(const ShaderCaps& caps);

  /// The GLSL dialect by the precision flag alone, for the callers without a device (tests, the
  /// diagnostic dumps).
  static const TextDialect& Dialect(bool precisionModifiers);

  /// Prints the complete source of one stage around its body.
  static std::string PrintStage(const TextDialect& dialect, const StageShellInputs& inputs);
};

}  // namespace tgfx
