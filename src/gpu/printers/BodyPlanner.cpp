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

#include "BodyPlanner.h"
#include <map>
#include <set>

namespace tgfx {
namespace {

/// The values whose printed name is a stage target or a builtin the printer spells itself; the
/// renamer must leave them alone. The two stage targets carry a role; gl_FragCoord is the one
/// built-in the IR references by name.
bool IsReservedName(const IRValue& value) {
  return value.role == IRStageRole::VertexPosition || value.role == IRStageRole::FragmentOutput ||
         value.debugName == "gl_FragCoord";
}

/// Adds the value and, through its defining expression, every value it reads. A value already in
/// the set had its whole subtree added, so the walk visits each value once.
void CollectReadValues(const ProgramIR& program, ValueID value, std::set<ValueID>* out) {
  if (value == INVALID_VALUE_ID || value >= program.values.size() || !out->insert(value).second) {
    return;
  }
  const auto& irValue = program.values[value];
  if (irValue.definingExpr != INVALID_EXPR_ID && irValue.definingExpr < program.exprs.size()) {
    for (const auto arg : ExprArgs(program.exprs[irValue.definingExpr])) {
      CollectReadValues(program, arg, out);
    }
  }
}

bool IsExpression(const ProgramIR& program, ValueID value) {
  return value < program.values.size() && program.values[value].kind == IRValueKind::Expr;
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
    for (const auto arg : ExprArgs(program.exprs[irValue.definingExpr])) {
      visit(arg);
    }
    if (staged[value] != 0) {
      order->push_back(value);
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
    case IRStatementKind::ForLoopBegin:
    case IRStatementKind::ForLoopEnd:
      break;
  }
  return BodyItemKind::Assign;
}

}  // namespace

ValueNames BodyPlanner::BuildNames(const ProgramIR& program) {
  ValueNames names = {};
  names.reserve(program.values.size());
  for (const auto& value : program.values) {
    names.push_back(value.debugName);
  }
  std::set<ValueID> referenced = {};
  for (const auto& statement : program.statements) {
    for (const auto id : {statement.dst.base, statement.src, statement.loopInit, statement.loopBound,
                          statement.loopStep}) {
      CollectReadValues(program, id, &referenced);
    }
  }
  // The interface owns the header's declarations, so a local must never take one of those names:
  // the declaration the body printed would shadow the resource the header declared.
  std::set<std::string> fixedNames = {};
  for (const auto& attribute : program.interface.attributes) {
    fixedNames.insert(attribute.name);
  }
  for (const auto& varying : program.interface.varyings) {
    fixedNames.insert(varying.name);
  }
  for (const auto& uniform : program.interface.uniforms) {
    fixedNames.insert(uniform.name);
  }
  for (const auto& sampler : program.interface.samplers) {
    fixedNames.insert(sampler.name);
  }
  // Only local and expression values own renameable names; count how many reachable values share
  // each. A name another kind of value carries is fixed as well.
  std::map<std::string, size_t> counts = {};
  for (const auto id : referenced) {
    const auto& value = program.values[id];
    if (value.kind == IRValueKind::Local || value.kind == IRValueKind::Expr) {
      if (!IsReservedName(value)) {
        ++counts[names[id]];
      }
    } else if (!names[id].empty()) {
      fixedNames.insert(names[id]);
    }
  }

  std::set<std::string> taken = fixedNames;
  std::vector<ValueID> pending = {};
  for (const auto id : referenced) {
    const auto& value = program.values[id];
    if (value.kind != IRValueKind::Local && value.kind != IRValueKind::Expr) {
      continue;
    }
    if (IsReservedName(value)) {
      continue;
    }
    const auto count = counts.find(names[id]);
    const bool keepsName = !names[id].empty() && count != counts.end() && count->second == 1 &&
                           fixedNames.count(names[id]) == 0;
    if (keepsName) {
      taken.insert(names[id]);
    } else {
      pending.push_back(id);
    }
  }
  // A generated name skips every name already in use, so it can never collide with a value that
  // kept its own name (the collision would print one declaration and two assignments).
  size_t counter = 0;
  for (const auto id : pending) {
    std::string candidate = {};
    do {
      candidate = "v" + std::to_string(counter++);
    } while (taken.count(candidate) != 0);
    names[id] = candidate;
    taken.insert(candidate);
  }
  return names;
}

BodyPlanner::BodyPlanner(const ProgramIR& program, const TextDialect& dialect)
    : program(&program), names_(BuildNames(program)), staged_(program.values.size(), 0) {
  // Every reference counts once: an operand slot of an expression and a statement source alike.
  std::vector<uint32_t> uses(program.values.size(), 0);
  for (const auto& expr : program.exprs) {
    for (const auto arg : ExprArgs(expr)) {
      if (IsExpression(program, arg)) {
        ++uses[arg];
      }
    }
  }
  for (const auto& statement : program.statements) {
    for (const auto source :
         {statement.src, statement.loopInit, statement.loopBound, statement.loopStep}) {
      if (IsExpression(program, source)) {
        ++uses[source];
      }
    }
  }
  for (size_t value = 0; value < program.values.size(); ++value) {
    if (IsExpression(program, static_cast<ValueID>(value)) && uses[value] >= 2) {
      staged_[value] = 1;
    }
  }
  // Two statements spell their source more than once: a discard tests three components of it, and
  // the clip-space store of a language that flips y reads it four times.
  for (const auto& statement : program.statements) {
    const bool flippedPosition =
        statement.kind == IRStatementKind::StoreOutput && dialect.flipPositionY &&
        statement.dst.base < program.values.size() &&
        program.values[statement.dst.base].role == IRStageRole::VertexPosition;
    const bool multipleReads = statement.kind == IRStatementKind::Discard || flippedPosition;
    if (multipleReads && IsExpression(program, statement.src)) {
      staged_[statement.src] = 1;
    }
  }
}

std::vector<BodyItem> BodyPlanner::plan(ShaderStage stage) const {
  const auto& program = *this->program;
  std::vector<BodyItem> items = {};
  items.reserve(program.statements.size());
  std::vector<uint32_t> visitStamps(program.values.size(), 0);
  std::vector<uint8_t> declared(program.values.size(), 0);
  // One list of declared values per open loop; the first entry is the function body.
  std::vector<std::vector<ValueID>> blocks(1);
  std::vector<ValueID> order = {};
  uint32_t stamp = 0;
  for (const auto& statement : program.statements) {
    if (statement.stage != stage) {
      continue;
    }
    if (statement.kind == IRStatementKind::ForLoopEnd) {
      items.push_back({BodyItemKind::LoopEnd, INVALID_VALUE_ID, statement});
      // The loop block is closed: what it declared is not visible to what follows.
      for (const auto value : blocks.back()) {
        declared[value] = 0;
      }
      blocks.pop_back();
      continue;
    }
    ++stamp;
    order.clear();
    const StagedCollector collector = {program, staged_, &visitStamps, stamp, &order};
    if (statement.kind == IRStatementKind::ForLoopBegin) {
      // The loop header reads its bound expressions before the loop opens, so their declarations
      // precede the loop.
      collector.visit(statement.loopInit);
      collector.visit(statement.loopBound);
      collector.visit(statement.loopStep);
    } else {
      collector.visit(statement.src);
    }
    for (const auto value : order) {
      // A value this block declared already is only read again.
      if (declared[value] != 0) {
        continue;
      }
      items.push_back({BodyItemKind::Declaration, value, {}});
      declared[value] = 1;
      blocks.back().push_back(value);
    }
    if (statement.kind == IRStatementKind::ForLoopBegin) {
      items.push_back({BodyItemKind::LoopBegin, INVALID_VALUE_ID, statement});
      blocks.emplace_back();
      continue;
    }
    items.push_back({ItemKindOf(statement.kind), INVALID_VALUE_ID, statement});
  }
  return items;
}

}  // namespace tgfx
