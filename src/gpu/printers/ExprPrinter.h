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
#include <vector>
#include "gpu/ir/ProgramIR.h"
#include "gpu/printers/TextDialect.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"

namespace tgfx {

/// The printed spelling of every value, indexed by ValueID. The planner builds it from the IR
/// debug names instead of rewriting them, so a program stays immutable once verified.
using ValueNames = std::vector<std::string>;

/// Which expression values print as a local, indexed by ValueID: nonzero when the body declared
/// the value ahead of its first use, zero when a reference expands the expression in place.
using StagedExprs = std::vector<uint8_t>;

/// Spells one ProgramIR value as a source expression. The printer owns no state: a value's text
/// follows from the IR, the names and the dialect alone. The dialect supplies the language for the
/// shared name tables and the spelling of a texture read, so no branch on the language stays here.
class ExprPrinter {
 public:
  /// Appends the value to out. A staged expression, a resource and a named local append their
  /// names; every other expression expands in place, operands first. Returns false and fills
  /// error when a value, a type or an operator has no spelling in the dialect.
  static bool Append(const ProgramIR& program, const ValueNames& names, const StagedExprs& staged,
                     const TextDialect& dialect, ValueID value, std::string* out,
                     std::string* error);

  /// Appends the test a conditional statement makes: `source > 0.0` for the greater-than-zero form
  /// and `left <op> right` for the two-operand forms. Each operand expands once, and every language
  /// here spells the comparisons the same way.
  static bool AppendCondition(const ProgramIR& program, const ValueNames& names,
                              const StagedExprs& staged, const TextDialect& dialect,
                              const IRStatement& statement, std::string* out, std::string* error);
};

}  // namespace tgfx
