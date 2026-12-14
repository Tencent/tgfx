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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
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
//   StoreOutput(output, min(max(...)))    DeclareExpr(v9)    v9  = coord / dim
//                                         DeclareExpr(v13)   v13 = tgfxTiledAxisCoord(...)
//                                         DeclareExpr(v17)   v17 = ...
//                                         StoreOutput        output = ...(v9, v13, v17)...
//
//   Staging rule: a pure expression the IR references twice or more becomes a local, declared
//   ahead of the first statement that reads it, operands before the expressions that read them.
//   A pure expression referenced once expands in place. This is a text-length choice only: an
//   effectful node (a sample, an operator call, a local read) carries its own anchored statement
//   in the IR, so its evaluation count and position never depend on this scan.
//
//   Scope rule: a declaration lands in the loop block of the statement that first reads it. The
//   block is forgotten when its loop closes, so a value read again afterwards is declared again
//   where it is read, and a value owned by an inner loop never escapes it.
//
//   Local rule: a body-owned local is declared by its first write in its block. A whole write
//   declares and initializes in one line; a component write declares the base on its own line
//   first. A stage target is never declared: the language or the shell owns its spelling.

/// What one planned entry prints.
enum class BodyItemKind {
  DeclareExpr,
  DeclareLocal,
  Assign,
  StoreOutput,
  StoreVarying,
  Discard,
  DiscardWhen,
  BreakWhen,
  LoopBegin,
  LoopEnd,
  IfBegin,
  IfEnd,
};

/// One entry of a planned stage body. The item only refers to IR values and statements; it never
/// copies an expression.
struct BodyItem {
  BodyItemKind kind = BodyItemKind::Assign;
  /// DeclareExpr and DeclareLocal: the value the entry declares.
  ValueID declared = INVALID_VALUE_ID;
  /// DeclareLocal: the first write of the local, whose source initializes it. An invalid source
  /// declares the local alone, ahead of the component write that follows it. Every other kind: the
  /// IR statement the entry prints.
  IRStatement statement = {};
};

/// Decides what a stage body declares and in which order, and names only what it declares.
class BodyPlanner {
 public:
  /// Which pure expression values print as a local, indexed by ValueID. Computed once per program
  /// and read by both stages. Only a repeated pure expression is staged, and only to keep the
  /// printed text short; an effectful node is already anchored by its own statement.
  static StagedExprs ComputeStaged(const ProgramIR& program);

  /// Orders one stage: the declarations each statement needs, then the statement. The staging
  /// flags come from ComputeStaged so both stages share one computation.
  static std::vector<BodyItem> Plan(const ProgramIR& program, const TextDialect& dialect,
                                    const StagedExprs& staged, ShaderStage stage);

  /// The printed spelling of every value, indexed by ValueID. Interface names, builtin outputs and
  /// a name another declared value keeps are fixed first; every other declared value receives a
  /// generated name in the order the items declare it. A value the items never declare keeps an
  /// empty spelling, because an expression that expands in place needs no name.
  static ValueNames AssignNames(const ProgramIR& program, const TextDialect& dialect,
                                ShaderStage stage, const std::vector<BodyItem>& items);
};

}  // namespace tgfx
