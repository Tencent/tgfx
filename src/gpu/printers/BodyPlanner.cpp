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

#include "BodyPlanner.h"
#include <map>
#include <set>
#include "gpu/ShaderBindingContract.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace {

bool IsExpression(const ProgramIR& program, ValueID value) {
  return value < program.values.size() && program.values[value].kind == IRValueKind::Expr;
}

/// Whether the stage body can declare a local of the type. The shell declares the types the body
/// cannot spell, so a local of such a type is the shell's to name.
bool IsBodyDeclaredType(const TextDialect& dialect, SLType type) {
  return ValueTypeName(dialect.language, type) != nullptr;
}

/// Whether the stage body owns the declaration of a local: the language or the shell spells a stage
/// target, and a type the body cannot declare stays with the shell.
bool IsBodyOwnedLocal(const ProgramIR& program, const TextDialect& dialect, ValueID value) {
  if (value >= program.values.size()) {
    return false;
  }
  const auto& irValue = program.values[value];
  return irValue.kind == IRValueKind::Local && irValue.role == IRStageRole::None &&
         IsBodyDeclaredType(dialect, irValue.type);
}

/// Collects the staged expressions among the values a statement reads, operands before the
/// expressions that read them. The visit stamp is the statement's own, so one shared array serves
/// the whole plan without ever being cleared.
struct StagedCollector {
  const ProgramIR& program;
  const StagedExprs& staged;
  std::vector<uint32_t>* visitStamps;
  uint32_t stamp;
  std::vector<ValueID>* order;

  void visit(ValueID value) const {
    if (value == INVALID_VALUE_ID || value >= program.values.size() ||
        (*visitStamps)[value] == stamp || !IsExpression(program, value)) {
      return;
    }
    (*visitStamps)[value] = stamp;
    const auto& irValue = program.values[value];
    for (const auto arg : ExprArgs(program, program.exprs[irValue.definingExpr])) {
      visit(arg);
    }
    if (staged[value] != 0) {
      order->push_back(value);
    }
  }
};

/// Collects the locals the statements read without a declaration in this body, in first-visit
/// order: a value is visited once, and only locals join. The explicit struct replaces a recursive
/// lambda, so the walk carries no type erasure.
struct NameReach {
  const ProgramIR& program;
  std::vector<ValueID>& order;
  std::vector<uint8_t>& listed;
  std::vector<uint8_t>& seen;

  void List(ValueID value) {
    if (value == INVALID_VALUE_ID || value >= program.values.size() || listed[value] != 0) {
      return;
    }
    listed[value] = 1;
    order.push_back(value);
  }

  void Visit(ValueID value) {
    if (value == INVALID_VALUE_ID || value >= program.values.size() || seen[value] != 0) {
      return;
    }
    seen[value] = 1;
    const auto& irValue = program.values[value];
    if (irValue.kind == IRValueKind::Local) {
      List(value);
    }
    if (irValue.definingExpr != INVALID_EXPR_ID && irValue.definingExpr < program.exprs.size()) {
      for (const auto arg : ExprArgs(program, program.exprs[irValue.definingExpr])) {
        Visit(arg);
      }
    }
  }
};

/// The item kind a statement prints as.
BodyItemKind ItemKindOf(IRStatementKind kind) {
  switch (kind) {
    case IRStatementKind::Assign:
      return BodyItemKind::Assign;
    case IRStatementKind::StoreOutput:
      return BodyItemKind::StoreOutput;
    case IRStatementKind::StoreVarying:
      return BodyItemKind::StoreVarying;
    case IRStatementKind::Discard:
      return BodyItemKind::Discard;
    case IRStatementKind::DiscardWhen:
      return BodyItemKind::DiscardWhen;
    case IRStatementKind::BreakWhen:
      return BodyItemKind::BreakWhen;
    case IRStatementKind::ForLoopBegin:
      return BodyItemKind::LoopBegin;
    case IRStatementKind::ForLoopEnd:
      return BodyItemKind::LoopEnd;
    case IRStatementKind::IfBegin:
      return BodyItemKind::IfBegin;
    case IRStatementKind::IfEnd:
      return BodyItemKind::IfEnd;
  }
  return BodyItemKind::Assign;
}

/// Whether a statement writes a destination the body may declare. A discard writes nothing.
bool WritesDestination(IRStatementKind kind) {
  return kind == IRStatementKind::Assign || kind == IRStatementKind::StoreOutput;
}

/// The names a stage body may not hand to a local: the interface, the stage targets and the uniform
/// block names. A local that took one would shadow what the header declared.
void ReserveFixedNames(const ProgramIR& program, const TextDialect& dialect, ShaderStage stage,
                       ValueNames* names, std::set<std::string>* reserved) {
  reserved->insert(VertexUniformBlockName);
  reserved->insert(FragmentUniformBlockName);
  reserved->insert(CUSTOM_COLOR_OUTPUT_NAME);
  for (size_t index = 0; index < program.values.size(); ++index) {
    auto& irValue = program.values[index];
    // A resource keeps the name the header declares it under, whichever way it was registered: the
    // interface table and a value interned by name must print the same spelling.
    if (irValue.kind != IRValueKind::Local && irValue.kind != IRValueKind::Expr) {
      (*names)[index] = irValue.debugName;
    } else if (irValue.kind == IRValueKind::Local && irValue.stage == stage) {
      if (irValue.role == IRStageRole::VertexPosition) {
        // A language that keeps the clip-space position in its stage output writes it there; GLSL
        // keeps the IR name.
        (*names)[index] =
            dialect.positionTarget != nullptr ? dialect.positionTarget : irValue.debugName;
      } else if (irValue.role == IRStageRole::FragmentOutput) {
        (*names)[index] = CUSTOM_COLOR_OUTPUT_NAME;
      } else if (irValue.role == IRStageRole::DestinationColor) {
        // The shell binds the fetched destination under the local's own name.
        (*names)[index] = irValue.debugName;
      }
    }
    if (!(*names)[index].empty()) {
      reserved->insert((*names)[index]);
    }
  }
}

}  // namespace

StagedExprs BodyPlanner::ComputeStaged(const ProgramIR& program) {
  StagedExprs staged(program.values.size(), 0);
  // Every reference counts once: an operand slot of an expression and a statement source alike.
  std::vector<uint32_t> uses(program.values.size(), 0);
  for (const auto& expr : program.exprs) {
    for (const auto arg : ExprArgs(program, expr)) {
      if (IsExpression(program, arg)) {
        ++uses[arg];
      }
    }
  }
  for (const auto& statements : {&program.vertexStatements, &program.fragmentStatements}) {
    for (const auto& statement : *statements) {
      for (const auto source : {statement.src, statement.condRight, statement.loopInit,
                                statement.loopBound, statement.loopStep}) {
        if (IsExpression(program, source)) {
          ++uses[source];
        }
      }
    }
  }
  for (size_t value = 0; value < program.values.size(); ++value) {
    if (IsExpression(program, static_cast<ValueID>(value)) && uses[value] >= 2) {
      staged[value] = 1;
    }
  }
  // Nothing else is staged. A statement that spells its source more than once (the discard test,
  // the flipped position store) pins that source in a local of its own when it prints, so the
  // printer's expansion count never reaches this scan.
  return staged;
}

std::vector<BodyItem> BodyPlanner::Plan(const ProgramIR& program, const TextDialect& dialect,
                                        const StagedExprs& staged, ShaderStage stage) {
  const auto& statements = program.StatementsOf(stage);
  std::vector<BodyItem> items = {};
  items.reserve(statements.size());
  std::vector<uint32_t> visitStamps(program.values.size(), 0);
  std::vector<uint8_t> declared(program.values.size(), 0);
  // One list of declared values per open block, a loop or a branch; the first entry is the
  // function body.
  std::vector<std::vector<ValueID>> blocks(1);
  std::vector<ValueID> order = {};
  uint32_t stamp = 0;
  for (const auto& statement : statements) {
    const bool closesBlock =
        statement.kind == IRStatementKind::ForLoopEnd || statement.kind == IRStatementKind::IfEnd;
    if (closesBlock) {
      items.push_back({ItemKindOf(statement.kind), INVALID_VALUE_ID, statement});
      if (blocks.size() <= 1) {
        // A stray loop end cannot come from the builder; a hand-built program reaching here
        // would pop the function body's own block and read past its end.
        break;
      }
      // The block is closed: what it declared is not visible to what follows.
      for (const auto value : blocks.back()) {
        declared[value] = 0;
      }
      blocks.pop_back();
      continue;
    }
    ++stamp;
    order.clear();
    const StagedCollector collector = {program, staged, &visitStamps, stamp, &order};
    if (statement.kind == IRStatementKind::ForLoopBegin) {
      // The loop header reads its bound expressions before the loop opens, so their declarations
      // precede the loop.
      collector.visit(statement.loopInit);
      collector.visit(statement.loopBound);
      collector.visit(statement.loopStep);
    } else {
      collector.visit(statement.src);
      // A branch test resolves as the branch opens, so a staged operand is declared ahead of it.
      if (statement.kind == IRStatementKind::IfBegin) {
        collector.visit(statement.condRight);
      }
    }
    for (const auto value : order) {
      // A value this block declared already is only read again.
      if (declared[value] != 0) {
        continue;
      }
      items.push_back({BodyItemKind::DeclareExpr, value, {}});
      declared[value] = 1;
      blocks.back().push_back(value);
    }
    if (statement.kind == IRStatementKind::ForLoopBegin) {
      items.push_back({BodyItemKind::LoopBegin, INVALID_VALUE_ID, statement});
      blocks.emplace_back();
      // The loop header declares its own counter inside the block it opens.
      declared[statement.loopCounter] = 1;
      blocks.back().push_back(statement.loopCounter);
      continue;
    }
    if (statement.kind == IRStatementKind::IfBegin) {
      // A branch declares no value of its own; what its body declares goes with the block it opens.
      items.push_back({BodyItemKind::IfBegin, INVALID_VALUE_ID, statement});
      blocks.emplace_back();
      continue;
    }
    if (IsBodyOwnedLocal(program, dialect, statement.dst.base) &&
        declared[statement.dst.base] == 0 && WritesDestination(statement.kind)) {
      declared[statement.dst.base] = 1;
      blocks.back().push_back(statement.dst.base);
      if (statement.dst.swizzle.count == 0) {
        // The first whole write declares and initializes the local in one line.
        items.push_back({BodyItemKind::DeclareLocal, statement.dst.base, statement});
        continue;
      }
      // A component write cannot declare through the whole-variable form, so the base is declared
      // on its own line first and the write follows.
      items.push_back({BodyItemKind::DeclareLocal, statement.dst.base, {}});
    }
    items.push_back({ItemKindOf(statement.kind), INVALID_VALUE_ID, statement});
  }
  return items;
}

ValueNames BodyPlanner::AssignNames(const ProgramIR& program, const TextDialect& dialect,
                                    ShaderStage stage, const std::vector<BodyItem>& items) {
  ValueNames names(program.values.size());
  std::set<std::string> reserved = {};
  ReserveFixedNames(program, dialect, stage, &names, &reserved);
  std::vector<ValueID> order = {};
  std::vector<uint8_t> listed(program.values.size(), 0);
  std::vector<uint8_t> seen(program.values.size(), 0);
  NameReach reach = {program, order, listed, seen};
  // The declarations come first, in the order the items declare them: they decide the numbering.
  for (const auto& item : items) {
    if (item.kind == BodyItemKind::LoopBegin) {
      reach.List(item.statement.loopCounter);
    } else if (item.declared != INVALID_VALUE_ID) {
      reach.List(item.declared);
    }
  }
  // A local a statement reads by name without declaring it in this body still needs a spelling:
  // a nameless one gets a generated name here, after every declaration took its turn. The walk
  // reaches every operand of every expression the statements read, because the printer spells a
  // local operand through its name. Only locals join: an expression that expands in place never
  // does, so it takes no name.
  for (const auto& item : items) {
    const auto& statement = item.statement;
    reach.Visit(statement.dst.base);
    reach.Visit(statement.src);
    reach.Visit(statement.loopInit);
    reach.Visit(statement.loopBound);
    reach.Visit(statement.loopStep);
    reach.Visit(statement.loopCounter);
  }
  // A debug name survives only when exactly one declared value carries it and nothing fixed owns
  // it. Two emitters that named a value alike therefore both move to generated names.
  std::map<std::string, size_t> counts = {};
  for (const auto value : order) {
    const auto& hint = program.values[value].debugName;
    if (!hint.empty()) {
      ++counts[hint];
    }
  }
  for (const auto value : order) {
    const auto& hint = program.values[value].debugName;
    if (!hint.empty() && counts[hint] == 1 && reserved.count(hint) == 0) {
      names[value] = hint;
      reserved.insert(hint);
    }
  }
  // The fixed and the kept names are all reserved before the first generated one, so a generated
  // name can never collide with a name a later declaration keeps.
  size_t counter = 0;
  for (const auto value : order) {
    if (!names[value].empty()) {
      continue;
    }
    std::string candidate = {};
    do {
      candidate = "v" + std::to_string(counter++);
    } while (reserved.count(candidate) != 0);
    names[value] = candidate;
    reserved.insert(candidate);
  }
  return names;
}

}  // namespace tgfx
