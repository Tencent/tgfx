/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <unordered_set>
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {
namespace {

bool HasValue(const ProgramIR& program, ValueID id) {
  return id != INVALID_VALUE_ID && id < program.values.size();
}

bool ValidateExpr(const ProgramIR& program, const IRExpr& expr, ValueID resultId,
                  std::string* error) {
  if (expr.id == INVALID_EXPR_ID || expr.id >= program.exprs.size()) {
    *error = "an expression has an invalid id";
    return false;
  }
  if (!HasValue(program, resultId)) {
    *error = "expression " + std::to_string(expr.id) + " has no result value";
    return false;
  }
  for (const auto argument : ExprArgs(expr)) {
    if (!HasValue(program, argument)) {
      *error = "expression " + std::to_string(expr.id) + " references an unknown value";
      return false;
    }
    if (argument >= resultId) {
      *error = "expression " + std::to_string(expr.id) + " references a later value";
      return false;
    }
  }
  if (expr.kind == IRExprKind::ConstantFloat && expr.type != SLType::Float) {
    *error = "a float constant must have float type";
    return false;
  }
  if (expr.kind == IRExprKind::ConstantInt && expr.type != SLType::Int) {
    *error = "an integer constant must have int type";
    return false;
  }
  if (expr.kind == IRExprKind::Swizzle && (ExprArgs(expr).size() != 1 || ExprData<SwizzleData>(expr)->mask.count == 0)) {
    *error = "a swizzle needs one operand and a swizzle spelling";
    return false;
  }
  if (expr.kind == IRExprKind::Swizzle && ExprArgs(expr)[0] < program.values.size()) {
    // A swizzle names components of its operand; a letter past the operand's width would print an
    // invalid expression and lose the draw at driver compile time, so it is a construction error.
    const auto& source = program.values[ExprArgs(expr)[0]];
    const auto components = static_cast<uint32_t>(SLTypeComponentCount(source.type));
    for (size_t index = 0; index < ExprData<SwizzleData>(expr)->mask.count; ++index) {
      const auto component = ExprData<SwizzleData>(expr)->mask.components[index];
      if (component >= components) {
        *error = "a swizzle reads a component the operand does not have";
        return false;
      }
    }
  }
  if (expr.kind == IRExprKind::Binary && ExprArgs(expr).size() != 2) {
    *error = "a binary expression needs two operands";
    return false;
  }
  if (expr.kind == IRExprKind::Call && ExprData<CallData>(expr)->op == INVALID_OPERATOR_ID) {
    *error = "a call needs an operator id";
    return false;
  }
  if (expr.kind == IRExprKind::Call) {
    const auto* operatorDesc = FindOperator(ExprData<CallData>(expr)->op);
    if (operatorDesc == nullptr) {
      *error = "a call references an unknown operator";
      return false;
    }
    if (expr.type != operatorDesc->returnType) {
      *error = "a call result type does not match the operator manifest";
      return false;
    }
    if (ExprArgs(expr).size() != operatorDesc->params.size()) {
      *error = "a call argument count does not match the operator manifest";
      return false;
    }
    for (size_t index = 0; index < ExprArgs(expr).size(); ++index) {
      const auto& argument = program.values[ExprArgs(expr)[index]];
      if (argument.type != operatorDesc->params[index].type) {
        *error = "argument " + std::to_string(index) + " of '" +
                 (operatorDesc->debugName != nullptr ? operatorDesc->debugName : "?") + "' is " +
                 std::to_string(static_cast<int>(argument.type)) + ", expected " +
                 std::to_string(static_cast<int>(operatorDesc->params[index].type));
        return false;
      }
    }
  }
  if (expr.kind == IRExprKind::TextureSample && ExprArgs(expr).size() != 2) {
    *error = "a texture sample needs a sampler and a coordinate";
    return false;
  }
  if (expr.kind == IRExprKind::Convert) {
    if (ExprArgs(expr).size() != 1 || !HasValue(program, ExprArgs(expr)[0])) {
      *error = "a conversion needs a source value";
      return false;
    }
  }
  return true;
}

bool ValidateStatement(const ProgramIR& program, const IRStatement& statement, std::string* error) {
  switch (statement.kind) {
    case IRStatementKind::Assign:
      if (!HasValue(program, statement.dst.base) || !HasValue(program, statement.src)) {
        *error = "an assignment references an unknown value";
        return false;
      }
      break;
    case IRStatementKind::ForLoopBegin:
      if (statement.loopInit == INVALID_VALUE_ID || !HasValue(program, statement.loopInit) ||
          statement.loopBound == INVALID_VALUE_ID || !HasValue(program, statement.loopBound)) {
        *error = "a for loop header references an unknown value";
        return false;
      }
      if (statement.loopStep == INVALID_VALUE_ID || !HasValue(program, statement.loopStep) ||
          program.values[statement.loopStep].type != SLType::Int) {
        *error = "a for loop header needs an integer step";
        return false;
      }
      break;
    case IRStatementKind::ForLoopEnd:
      break;
    case IRStatementKind::StoreOutput:
      if (!HasValue(program, statement.dst.base) || !HasValue(program, statement.src)) {
        *error = "an output store references an unknown value";
        return false;
      }
      break;
    case IRStatementKind::Discard:
      if (!HasValue(program, statement.src)) {
        *error = "a discard references an unknown condition value";
        return false;
      }
      break;
    case IRStatementKind::StoreVarying:
      if (!HasValue(program, statement.dst.base) || !HasValue(program, statement.src)) {
        *error = "a varying store references an unknown value";
        return false;
      }
      break;
  }
  return true;
}

bool ValidateLoopBalance(const std::vector<IRStatement>& statements, ShaderStage stage,
                         std::string* error) {
  int depth = 0;
  for (const auto& statement : statements) {
    if (statement.stage != stage) {
      continue;
    }
    if (statement.kind == IRStatementKind::ForLoopBegin) {
      ++depth;
    } else if (statement.kind == IRStatementKind::ForLoopEnd) {
      if (depth == 0) {
        *error = "a for loop end has no matching begin";
        return false;
      }
      --depth;
    }
  }
  if (depth != 0) {
    *error = "a for loop begin has no matching end";
    return false;
  }
  return true;
}

bool ValidateInterface(const InterfaceIR& interface, std::string* error) {
  // Half-typed attributes are rejected here instead of at print time: no printer can spell a
  // half vertex attribute, and a silent drop would lose the draw without a trace.
  for (const auto& attribute : interface.attributes) {
    if (attribute.type == SLType::Half || attribute.type == SLType::Half2 ||
        attribute.type == SLType::Half3 || attribute.type == SLType::Half4) {
      *error = "attribute '" + attribute.name + "' uses a Half type the printers cannot spell";
      return false;
    }
  }
  for (size_t i = 0; i < interface.uniformBlocks.size(); ++i) {
    const auto& block = interface.uniformBlocks[i];
    if (block.size % 16 != 0) {
      *error = "a uniform block size must be aligned to 16 bytes";
      return false;
    }
    for (size_t j = i + 1; j < interface.uniformBlocks.size(); ++j) {
      if (block.stage == interface.uniformBlocks[j].stage) {
        *error = "the interface contains two uniform blocks for one stage";
        return false;
      }
    }
  }
  for (const auto& block : interface.uniformBlocks) {
    const ResourceBinding* binding = nullptr;
    for (const auto& candidate : interface.bindings) {
      if (candidate.kind == BindingKind::UniformBuffer && candidate.stage == block.stage) {
        binding = &candidate;
        break;
      }
    }
    if (binding == nullptr) {
      *error = "a uniform block has no matching resource binding";
      return false;
    }
    if (binding->binding != block.binding) {
      *error = "a uniform block binding does not match its resource binding";
      return false;
    }
  }
  for (const auto& uniform : interface.uniforms) {
    if (uniform.count > 1 && (uniform.arrayStride == 0 || uniform.arrayStride % 16 != 0 ||
                              uniform.size != uniform.arrayStride * uniform.count)) {
      *error = "uniform array '" + uniform.name + "' has invalid std140 layout";
      return false;
    }
    if (uniform.count > 1) {
      // MSL and WGSL stride an array element by its natural size, which equals the std140 stride
      // only for the types below: a float2 array (std140 stride 16, native 8) would silently read
      // the wrong elements on Metal and WebGPU.
      bool portable = false;
      switch (uniform.type) {
        case SLType::Float3:
        case SLType::Int3:
        case SLType::Float4:
        case SLType::Int4:
        case SLType::Float3x3:
        case SLType::Float4x4:
          portable = true;
          break;
        default:
          break;
      }
      if (!portable) {
        *error = "uniform array '" + uniform.name +
                 "' uses an element type whose stride differs on Metal and WebGPU";
        return false;
      }
    }
    const UniformBlockIR* block = nullptr;
    for (const auto& candidate : interface.uniformBlocks) {
      if (candidate.stage == uniform.stage) {
        block = &candidate;
        break;
      }
    }
    if (block == nullptr) {
      *error = "uniform '" + uniform.name + "' has no uniform block";
      return false;
    }
    if (uniform.offset + uniform.size > block->size) {
      *error = "uniform '" + uniform.name + "' exceeds its uniform block";
      return false;
    }
  }
  // The upload writes the members in declaration order; two members sharing bytes would let one
  // write clobber another, and nothing downstream would notice.
  for (const auto& block : interface.uniformBlocks) {
    uint32_t cursor = 0;
    for (const auto& uniform : interface.uniforms) {
      if (uniform.stage != block.stage) {
        continue;
      }
      if (uniform.offset < cursor) {
        *error = "uniform '" + uniform.name + "' overlaps the previous member";
        return false;
      }
      cursor = uniform.offset + uniform.size;
    }
  }
  for (size_t i = 0; i < interface.bindings.size(); ++i) {
    const auto& first = interface.bindings[i];
    if (first.kind != BindingKind::Attribute && first.kind != BindingKind::Varying &&
        first.kind != BindingKind::Sampler) {
      continue;
    }
    for (size_t j = i + 1; j < interface.bindings.size(); ++j) {
      const auto& second = interface.bindings[j];
      if (first.kind != second.kind || first.stage != second.stage) {
        continue;
      }
      const bool duplicate = first.kind == BindingKind::Sampler ? first.binding == second.binding
                                                                : first.location == second.location;
      if (duplicate) {
        *error = "the interface contains a duplicate resource binding";
        return false;
      }
    }
  }
  return true;
}

}  // namespace

bool ValidateProgramIR(const ProgramIR& program, std::string* error) {
  if (error == nullptr) {
    return false;
  }
  for (size_t index = 0; index < program.values.size(); ++index) {
    const auto& value = program.values[index];
    if (value.id != static_cast<ValueID>(index)) {
      *error = "value ids must match their declaration order";
      return false;
    }
    if ((value.kind == IRValueKind::Expr || value.kind == IRValueKind::Constant) &&
        value.definingExpr == INVALID_EXPR_ID) {
      *error = "an expression value has no defining expression";
      return false;
    }
    if (value.kind != IRValueKind::Expr && value.kind != IRValueKind::Constant &&
        value.definingExpr != INVALID_EXPR_ID) {
      *error = "a resource or local value cannot have a defining expression";
      return false;
    }
  }
  // The value side owns the expression link: one table resolves each expression's result, so the
  // two sides cannot disagree the way the retired IRExpr::result field allowed.
  std::vector<ValueID> resultOf(program.exprs.size(), INVALID_VALUE_ID);
  for (const auto& value : program.values) {
    if (value.definingExpr != INVALID_EXPR_ID && value.definingExpr < resultOf.size()) {
      resultOf[value.definingExpr] = value.id;
    }
  }
  for (const auto& expr : program.exprs) {
    if (!ValidateExpr(program, expr, resultOf[expr.id], error)) {
      return false;
    }
  }
  for (const auto& statement : program.statements) {
    if (!ValidateStatement(program, statement, error)) {
      return false;
    }
  }
  if (!ValidateLoopBalance(program.statements, ShaderStage::Vertex, error) ||
      !ValidateLoopBalance(program.statements, ShaderStage::Fragment, error)) {
    return false;
  }
  // A fragment statement may read the interface values it declares and any value a fragment
  // emitter created, but never a vertex-stage local or expression: the stages compile separately,
  // so the printed body would reference a name the fragment shader never declares.
  // The walk follows expression arguments: a statement source that names an expression is only the
  // first hop, and the vertex-stage local it reads may sit several arguments deep.
  std::vector<ValueID> pending = {};
  for (const auto& statement : program.statements) {
    if (statement.stage == ShaderStage::Fragment) {
      pending.push_back(statement.src);
    }
  }
  std::unordered_set<ValueID> visited = {};
  while (!pending.empty()) {
    const auto id = pending.back();
    pending.pop_back();
    if (id == INVALID_VALUE_ID || id >= program.values.size() || !visited.insert(id).second) {
      continue;
    }
    const auto& value = program.values[id];
    if (value.stage == ShaderStage::Vertex &&
        (value.kind == IRValueKind::Local || value.kind == IRValueKind::Expr)) {
      *error = "a fragment statement reads the vertex-stage value '" + value.debugName + "'";
      return false;
    }
    if (value.definingExpr != INVALID_EXPR_ID && value.definingExpr < program.exprs.size()) {
      for (const auto arg : ExprArgs(program.exprs[value.definingExpr])) {
        pending.push_back(arg);
      }
    }
  }
  return ValidateInterface(program.interface, error);
}

}  // namespace tgfx
