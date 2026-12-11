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

namespace tgfx {

/// Writes the items the planner ordered as the stage bodies. The printer decides nothing: every
/// name, every declaration and their order come from the planner, and every expression is spelled
/// by ExprPrinter in the dialect's language.
class ProgramBodyPrinter {
 public:
  /// Names the values, stages the repeated expressions and prints both stage bodies of one
  /// program in one pass over the IR. The bodies carry no entry point and no closing brace; the
  /// stage shells add them. Returns false when an item cannot be spelled, so the caller reports
  /// the gap. The printer spells what the IR says; whether the program satisfies the stage
  /// contract is ValidateProgramIR's answer, asked once before any backend runs.
  static bool Print(const ProgramIR& program, const TextDialect& dialect, std::string* vertexBody,
                    std::string* fragmentBody);
};

}  // namespace tgfx
