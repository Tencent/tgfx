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

#include <vector>
#include "gpu/ir/ProgramIR.h"
#include "gpu/printers/ExprPrinter.h"
#include "gpu/printers/TextDialect.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

// The planner turns one stage's statements into the exact sequence the printer writes, so the
// printer itself makes no decision:
//
//   IR statements (in order)              items
//   --------------------------            ------------------------------------------
//   StoreOutput(output, min(max(...)))    Declaration(v9)    v9  = coord / dim
//                                         Declaration(v13)   v13 = tgfxTiledAxisCoord(...)
//                                         Declaration(v17)   v17 = ...
//                                         StoreOutput        output = ...(v9, v13, v17)...
//
//   Staging rule: an expression the IR references twice or more becomes a local, declared ahead
//   of the first statement that reads it, operands before the expressions that read them. An
//   expression referenced once expands in place. This gives the text route the same evaluation
//   count as the SPIR-V route, which gives every value one instruction.
//
//   Scope rule: a declaration lands in the loop block of the statement that first reads it. The
//   block is forgotten when its loop closes, so a value read again afterwards is declared again
//   where it is read, and a value owned by an inner loop never escapes it.

/// What one planned entry prints.
enum class BodyItemKind { Declaration, Assign, StoreOutput, StoreVarying, Discard, LoopBegin, LoopEnd };

/// One entry of a planned stage body.
struct BodyItem {
  BodyItemKind kind = BodyItemKind::Assign;
  /// Declaration: the expression value the entry declares as a local.
  ValueID declared = INVALID_VALUE_ID;
  /// Every other kind: the IR statement the entry prints.
  IRStatement statement = {};
};

/// Names every value, decides which expressions become locals and orders a stage's items. The
/// names and the staging are computed once per program; the items are planned per stage.
class BodyPlanner {
 public:
  BodyPlanner(const ProgramIR& program, const TextDialect& dialect);

  /// Builds the spelling of every value: two emitters that named a value alike (or left it
  /// nameless) get stable generated names, so a printed reference and a printed definition can
  /// only match when they are the same value. Interface-owned names and builtin outputs keep
  /// theirs. The IR is only read, never rewritten.
  static ValueNames BuildNames(const ProgramIR& program);

  const ValueNames& names() const {
    return names_;
  }

  /// Which expression values print as a local, indexed by ValueID.
  const StagedExprs& staged() const {
    return staged_;
  }

  /// Orders one stage: the declarations each statement needs, then the statement.
  std::vector<BodyItem> plan(ShaderStage stage) const;

 private:
  const ProgramIR* program = nullptr;
  ValueNames names_ = {};
  StagedExprs staged_ = {};
};

}  // namespace tgfx
