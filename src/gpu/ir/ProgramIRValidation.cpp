///////////////////////////////////////////////////////////////////////////////////////////////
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
///////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/ProgramIRValidation.h"
#include <string>
#include "gpu/ir/IRTypeRules.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {
namespace {

const char* StageName(ShaderStage stage) {
  return stage == ShaderStage::Vertex ? "vertex" : "fragment";
}

const char* ExprKindName(IRExprKind kind) {
  switch (kind) {
    case IRExprKind::ConstantFloat:
    case IRExprKind::ConstantInt:
      return "constant";
    case IRExprKind::Swizzle:
      return "swizzle";
    case IRExprKind::Construct:
      return "construct";
    case IRExprKind::Binary:
      return "binary";
    case IRExprKind::Call:
      return "call";
    case IRExprKind::TextureSample:
      return "texture read";
    case IRExprKind::Builtin:
      return "builtin";
    case IRExprKind::Convert:
      return "conversion";
    case IRExprKind::Index:
      return "array element";
    case IRExprKind::Invalid:
      return "empty";
  }
  return "expression";
}

bool HasValue(const ProgramIR& program, ValueID id) {
  return id != INVALID_VALUE_ID && id < program.values.size();
}

bool CheckOperandStage(const ProgramIR& program, ValueID id, ShaderStage stage, const char* role,
                       std::string* error) {
  if (!HasValue(program, id)) {
    *error = std::string("the ") + StageName(stage) + " statement's " + role +
             " references an unknown value";
    return false;
  }
  const auto& value = program.values[id];
  if (!HasNoStorage(value) && value.stage != stage) {
    *error = std::string("the ") + StageName(stage) + " statement's " + role +
             " reads the value '" + value.debugName + "' the other stage created";
    return false;
  }
  return true;
}

/// Whether a value created inside a loop is still in scope at the given statement. Loops nest
/// properly, so the innermost open loop at the value's creation covers every enclosing one.
bool IsScopeOpen(uint32_t scope, size_t statementIndex, const std::vector<size_t>& closeIndex) {
  if (scope == NO_SCOPE) {
    return true;
  }
  if (scope >= closeIndex.size()) {
    return false;
  }
  return scope < statementIndex && statementIndex < closeIndex[scope];
}

bool CheckOperandScope(const ProgramIR& program, ValueID id, size_t statementIndex,
                       const std::vector<size_t>& closeIndex, const char* role,
                       std::string* error) {
  if (!HasValue(program, id)) {
    return true;
  }
  const auto& value = program.values[id];
  if (HasNoStorage(value) || IsScopeOpen(value.scope, statementIndex, closeIndex)) {
    return true;
  }
  *error = std::string("the ") + role + " reads the value '" + value.debugName +
           "' outside the loop that owns it";
  return false;
}

bool FailPayload(std::string* error, ExprID exprId, IRExprKind kind) {
  *error = "expression " + std::to_string(exprId) + " is a " + ExprKindName(kind) +
           " but carries another payload";
  return false;
}

bool FailResultType(std::string* error, ExprID exprId, SLType expected, SLType actual) {
  *error = "expression " + std::to_string(exprId) + " declares type " +
           std::to_string(static_cast<int>(actual)) + " but its operands produce " +
           std::to_string(static_cast<int>(expected));
  return false;
}

bool ValidateCall(const ProgramIR& program, const IRExpr& expr, const CallData& call,
                  std::string* error) {
  if (call.op == INVALID_OPERATOR_ID) {
    *error = "a call needs an operator id";
    return false;
  }
  const auto* operatorDesc = FindOperator(call.op);
  if (operatorDesc == nullptr) {
    *error = "a call references an unknown operator";
    return false;
  }
  if (expr.type != operatorDesc->returnType) {
    *error = "a call result type does not match the operator manifest";
    return false;
  }
  if (call.args.size() != operatorDesc->params.size()) {
    *error = "a call argument count does not match the operator manifest";
    return false;
  }
  for (size_t index = 0; index < call.args.size(); ++index) {
    if (!HasValue(program, call.args[index])) {
      *error = "a call argument references an unknown value";
      return false;
    }
    const auto& argument = program.values[call.args[index]];
    if (argument.type != operatorDesc->params[index].type) {
      *error = "argument " + std::to_string(index) + " of '" +
               (operatorDesc->debugName != nullptr ? operatorDesc->debugName : "?") + "' is " +
               std::to_string(static_cast<int>(argument.type)) + ", expected " +
               std::to_string(static_cast<int>(operatorDesc->params[index].type));
      return false;
    }
  }
  return true;
}

bool IsScopeReachable(uint32_t scope, uint32_t currentScope,
                      const std::vector<size_t>& closeIndex) {
  if (scope == NO_SCOPE || scope == currentScope) {
    return true;
  }
  return IsScopeOpen(scope, currentScope, closeIndex);
}

bool ValidateExpr(const ProgramIR& program, const IRExpr& expr, ValueID resultId,
                  const std::vector<size_t>& closeIndex, std::string* error) {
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
    const auto& value = program.values[argument];
    if (!HasNoStorage(value) && value.stage != program.values[resultId].stage) {
      *error = "expression " + std::to_string(expr.id) + " reads the value '" + value.debugName +
               "' the other stage created";
      return false;
    }
    if (!HasNoStorage(value) &&
        !IsScopeReachable(value.scope, program.values[resultId].scope, closeIndex)) {
      *error = "expression " + std::to_string(expr.id) + " reads the value '" + value.debugName +
               "' outside the loop that owns it";
      return false;
    }
  }
  SLType derived = SLType::Void;
  switch (ExprTag(expr)) {
    case IRExprKind::ConstantFloat: {
      if (ExprData<FloatConstantData>(expr) == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      if (expr.type != SLType::Float) {
        *error = "a float constant must have float type";
        return false;
      }
      return true;
    }
    case IRExprKind::ConstantInt: {
      if (ExprData<IntConstantData>(expr) == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      if (expr.type != SLType::Int) {
        *error = "an integer constant must have int type";
        return false;
      }
      return true;
    }
    case IRExprKind::Swizzle: {
      const auto* data = ExprData<SwizzleData>(expr);
      if (data == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      if (data->args.size() != 1) {
        *error = "a swizzle needs one operand";
        return false;
      }
      if (!HasValue(program, data->args[0])) {
        *error = "a swizzle references an unknown value";
        return false;
      }
      if (!TypeCheckSwizzle(program.values[data->args[0]].type, data->mask, &derived, error)) {
        return false;
      }
      if (derived != expr.type) {
        return FailResultType(error, expr.id, derived, expr.type);
      }
      return true;
    }
    case IRExprKind::Construct: {
      const auto* data = ExprData<ConstructData>(expr);
      if (data == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      std::vector<SLType> operands = {};
      for (const auto argument : data->args) {
        if (!HasValue(program, argument)) {
          *error = "a construct operand references an unknown value";
          return false;
        }
        operands.push_back(program.values[argument].type);
      }
      return TypeCheckConstruct(expr.type, operands, error);
    }
    case IRExprKind::Binary: {
      const auto* data = ExprData<BinaryData>(expr);
      if (data == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      if (data->args.size() != 2) {
        *error = "a binary expression needs two operands";
        return false;
      }
      if (!HasValue(program, data->args[0]) || !HasValue(program, data->args[1])) {
        *error = "a binary operand references an unknown value";
        return false;
      }
      if (!TypeCheckBinary(data->op, program.values[data->args[0]].type,
                           program.values[data->args[1]].type, &derived, error)) {
        return false;
      }
      if (derived != expr.type) {
        return FailResultType(error, expr.id, derived, expr.type);
      }
      return true;
    }
    case IRExprKind::Call: {
      const auto* data = ExprData<CallData>(expr);
      if (data == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      return ValidateCall(program, expr, *data, error);
    }
    case IRExprKind::TextureSample: {
      const auto* data = ExprData<SampleData>(expr);
      if (data == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      if (data->args.size() != 2) {
        *error = "a texture sample needs a sampler and a coordinate";
        return false;
      }
      if (!HasValue(program, data->args[0]) || !HasValue(program, data->args[1])) {
        *error = "a texture sample references an unknown value";
        return false;
      }
      const auto samplerType = program.values[data->args[0]].type;
      if (data->samplerType != SLType::Void && data->samplerType != samplerType) {
        *error = "a texture sample records a sampler type its sampler does not have";
        return false;
      }
      if (!TypeCheckSample(samplerType, program.values[data->args[1]].type, &derived, error)) {
        return false;
      }
      if (derived != expr.type) {
        return FailResultType(error, expr.id, derived, expr.type);
      }
      return true;
    }
    case IRExprKind::Builtin: {
      const auto* data = ExprData<BuiltinData>(expr);
      if (data == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      if (data->builtin != IRBuiltin::FragCoord) {
        *error = "a builtin read names an unknown builtin";
        return false;
      }
      if (program.values[resultId].stage != ShaderStage::Fragment) {
        *error = "a builtin read belongs to the fragment stage";
        return false;
      }
      if (expr.type != SLType::Float4) {
        *error = "a builtin read must have float4 type";
        return false;
      }
      return true;
    }
    case IRExprKind::Convert: {
      const auto* data = ExprData<ConvertData>(expr);
      if (data == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      if (data->args.size() != 1) {
        *error = "a conversion needs one source value";
        return false;
      }
      if (!HasValue(program, data->args[0])) {
        *error = "a conversion references an unknown value";
        return false;
      }
      return TypeCheckConvert(program.values[data->args[0]].type, expr.type, error);
    }
    case IRExprKind::Index: {
      const auto* data = ExprData<IndexData>(expr);
      if (data == nullptr) {
        return FailPayload(error, expr.id, ExprTag(expr));
      }
      if (data->args.size() != 2) {
        *error = "an array element needs an array and an index";
        return false;
      }
      if (!HasValue(program, data->args[0]) || !HasValue(program, data->args[1])) {
        *error = "an array element references an unknown value";
        return false;
      }
      const auto base = data->args[0];
      const UniformIR* uniform = nullptr;
      for (const auto& candidate : program.interface.uniforms) {
        if (candidate.value == base) {
          uniform = &candidate;
          break;
        }
      }
      if (uniform == nullptr || uniform->count < 2) {
        *error = "an array element reads a value that is not a uniform array";
        return false;
      }
      if (program.values[data->args[1]].type != SLType::Int) {
        *error = "an array index must be an int value";
        return false;
      }
      if (expr.type != uniform->type) {
        *error = "an array element type does not match its uniform";
        return false;
      }
      const auto& indexValue = program.values[data->args[1]];
      if (indexValue.kind == IRValueKind::Constant &&
          indexValue.definingExpr < program.exprs.size()) {
        const auto* constant = ExprData<IntConstantData>(program.exprs[indexValue.definingExpr]);
        if (constant != nullptr && constant->bits >= uniform->count) {
          *error = "an array element index is outside the uniform array";
          return false;
        }
      }
      return true;
    }
    case IRExprKind::Invalid: {
      *error = "expression " + std::to_string(expr.id) + " carries no payload";
      return false;
    }
  }
  return true;
}

bool ValidateAssign(const ProgramIR& program, const IRStatement& statement, size_t statementIndex,
                    const std::vector<size_t>& closeIndex, std::string* error) {
  if (!HasValue(program, statement.dst.base) || !HasValue(program, statement.src)) {
    *error = "an assignment references an unknown value";
    return false;
  }
  const auto dstRole = program.values[statement.dst.base].role;
  if (dstRole == IRStageRole::FragmentOutput || dstRole == IRStageRole::VertexPosition) {
    *error = "an assignment cannot write a stage output";
    return false;
  }
  if (!CheckOperandStage(program, statement.dst.base, statement.stage, "destination", error) ||
      !CheckOperandStage(program, statement.src, statement.stage, "source", error)) {
    return false;
  }
  if (!CheckOperandScope(program, statement.dst.base, statementIndex, closeIndex, "assignment",
                         error) ||
      !CheckOperandScope(program, statement.src, statementIndex, closeIndex, "assignment", error)) {
    return false;
  }
  const auto dstType = program.values[statement.dst.base].type;
  const auto srcType = program.values[statement.src].type;
  if (statement.dst.swizzle.empty()) {
    if (FamilyOf(dstType) != FamilyOf(srcType)) {
      *error = "an assignment mixes an integer with a float value";
      return false;
    }
    return true;
  }
  SwizzleMask mask = {};
  if (!ParseSwizzleMask(statement.dst.swizzle, &mask)) {
    *error = "an assignment writes a component spelling the destination does not have";
    return false;
  }
  SLType selected = SLType::Void;
  if (!TypeCheckSwizzle(dstType, mask, &selected, error)) {
    return false;
  }
  if (FamilyOf(selected) != FamilyOf(srcType)) {
    *error = "an assignment mixes an integer with a float value";
    return false;
  }
  return true;
}

bool ValidateLoopHeader(const ProgramIR& program, const IRStatement& statement,
                        size_t statementIndex, const std::vector<size_t>& closeIndex,
                        std::string* error) {
  if (!HasValue(program, statement.loopInit) || !HasValue(program, statement.loopBound)) {
    *error = "a for loop header references an unknown value";
    return false;
  }
  if (program.values[statement.loopInit].type != SLType::Int) {
    *error = "a for loop header needs an integer initial value";
    return false;
  }
  if (program.values[statement.loopBound].type != SLType::Int) {
    *error = "a for loop header needs an integer bound";
    return false;
  }
  if (statement.loopStep == INVALID_VALUE_ID || !HasValue(program, statement.loopStep) ||
      program.values[statement.loopStep].type != SLType::Int) {
    *error = "a for loop header needs an integer step";
    return false;
  }
  if (!HasValue(program, statement.loopCounter)) {
    *error = "a for loop header needs a counter value";
    return false;
  }
  if (program.values[statement.loopCounter].type != SLType::Int) {
    *error = "a for loop counter must have int type";
    return false;
  }
  if (program.values[statement.loopCounter].scope != statementIndex) {
    *error = "a for loop counter must belong to its own loop";
    return false;
  }
  if (program.values[statement.loopCounter].debugName.empty()) {
    *error = "a for loop counter needs a name to print";
    return false;
  }
  if (!CheckOperandStage(program, statement.loopInit, statement.stage, "loop initial value",
                         error) ||
      !CheckOperandStage(program, statement.loopBound, statement.stage, "loop bound", error) ||
      !CheckOperandStage(program, statement.loopStep, statement.stage, "loop step", error)) {
    return false;
  }
  if (!CheckOperandScope(program, statement.loopInit, statementIndex, closeIndex, "loop header",
                         error) ||
      !CheckOperandScope(program, statement.loopBound, statementIndex, closeIndex, "loop header",
                         error) ||
      !CheckOperandScope(program, statement.loopStep, statementIndex, closeIndex, "loop header",
                         error)) {
    return false;
  }
  return true;
}

bool ValidateStatement(const ProgramIR& program, const IRStatement& statement,
                       size_t statementIndex, const std::vector<size_t>& closeIndex,
                       std::string* error) {
  switch (statement.kind) {
    case IRStatementKind::Assign:
      return ValidateAssign(program, statement, statementIndex, closeIndex, error);
    case IRStatementKind::ForLoopBegin:
      return ValidateLoopHeader(program, statement, statementIndex, closeIndex, error);
    case IRStatementKind::ForLoopEnd:
      return true;
    case IRStatementKind::StoreOutput:
      if (!HasValue(program, statement.dst.base) || !HasValue(program, statement.src)) {
        *error = "an output store references an unknown value";
        return false;
      }
      {
        const auto role = program.values[statement.dst.base].role;
        const bool fragmentColor =
            role == IRStageRole::FragmentOutput && statement.stage == ShaderStage::Fragment;
        const bool vertexPosition =
            role == IRStageRole::VertexPosition && statement.stage == ShaderStage::Vertex;
        if (!fragmentColor && !vertexPosition) {
          *error = "an output store targets a value that is not a stage output of its stage";
          return false;
        }
      }
      return CheckOperandStage(program, statement.dst.base, statement.stage, "output", error) &&
             CheckOperandStage(program, statement.src, statement.stage, "source", error) &&
             CheckOperandScope(program, statement.dst.base, statementIndex, closeIndex, "output",
                               error) &&
             CheckOperandScope(program, statement.src, statementIndex, closeIndex, "output", error);
    case IRStatementKind::Discard:
      if (!HasValue(program, statement.src)) {
        *error = "a discard references an unknown condition value";
        return false;
      }
      return CheckOperandStage(program, statement.src, statement.stage, "discard condition",
                               error) &&
             CheckOperandScope(program, statement.src, statementIndex, closeIndex,
                               "discard condition", error);
    case IRStatementKind::StoreVarying:
      if (statement.stage != ShaderStage::Vertex) {
        *error = "a varying store was recorded in a fragment statement";
        return false;
      }
      if (!HasValue(program, statement.dst.base) || !HasValue(program, statement.src)) {
        *error = "a varying store references an unknown value";
        return false;
      }
      return CheckOperandStage(program, statement.dst.base, statement.stage, "varying", error) &&
             CheckOperandStage(program, statement.src, statement.stage, "source", error) &&
             CheckOperandScope(program, statement.src, statementIndex, closeIndex, "varying store",
                               error);
  }
  return true;
}

/// Fills the index of the ForLoopEnd that closes every ForLoopBegin and reports an unbalanced
/// loop. The statement list carries both stages, so each stage has to balance on its own.
bool ComputeLoopClose(const std::vector<IRStatement>& statements, std::vector<size_t>* closeIndex,
                      std::string* error) {
  closeIndex->assign(statements.size(), statements.size());
  for (const auto stage : {ShaderStage::Vertex, ShaderStage::Fragment}) {
    std::vector<size_t> open = {};
    for (size_t index = 0; index < statements.size(); ++index) {
      const auto& statement = statements[index];
      if (statement.stage != stage) {
        continue;
      }
      if (statement.kind == IRStatementKind::ForLoopBegin) {
        open.push_back(index);
      } else if (statement.kind == IRStatementKind::ForLoopEnd) {
        if (open.empty()) {
          *error = "a for loop end has no matching begin";
          return false;
        }
        (*closeIndex)[open.back()] = index;
        open.pop_back();
      }
    }
    if (!open.empty()) {
      *error = "a for loop begin has no matching end";
      return false;
    }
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
  // Every location-based backend declares an attribute at its location and nothing else, so a gap
  // would leave a slot the pipeline binds and no shader reads.
  for (size_t index = 0; index < interface.attributes.size(); ++index) {
    if (interface.attributes[index].location != index) {
      *error = "attribute locations must follow the declaration order without gaps";
      return false;
    }
  }
  for (size_t index = 0; index < interface.varyings.size(); ++index) {
    if (interface.varyings[index].location != index) {
      *error = "varying locations must follow the declaration order without gaps";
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
  error->clear();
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
  // two sides cannot disagree. A duplicate or an out-of-range link is rejected here, before any
  // expression check reads the table.
  std::vector<ValueID> resultOf(program.exprs.size(), INVALID_VALUE_ID);
  for (const auto& value : program.values) {
    if (value.definingExpr == INVALID_EXPR_ID) {
      continue;
    }
    if (value.definingExpr >= resultOf.size()) {
      *error = "a value defines an expression outside the expression table";
      return false;
    }
    if (resultOf[value.definingExpr] != INVALID_VALUE_ID) {
      *error = "two values define expression " + std::to_string(value.definingExpr);
      return false;
    }
    resultOf[value.definingExpr] = value.id;
  }
  // The scope check needs to know where every loop closes before it reads a single expression.
  std::vector<size_t> closeIndex = {};
  if (!ComputeLoopClose(program.statements, &closeIndex, error)) {
    return false;
  }
  for (size_t index = 0; index < program.exprs.size(); ++index) {
    const auto& expr = program.exprs[index];
    if (expr.id != static_cast<ExprID>(index)) {
      *error = "expression ids must match their declaration order";
      return false;
    }
    if (!ValidateExpr(program, expr, resultOf[index], closeIndex, error)) {
      return false;
    }
  }
  for (size_t index = 0; index < program.statements.size(); ++index) {
    if (!ValidateStatement(program, program.statements[index], index, closeIndex, error)) {
      return false;
    }
  }
  // A fragment stage that never writes the color output assembles into a draw that produces
  // nothing, and no later pass can tell that apart from an intended no-op. The vertex position
  // keeps its per-backend check: a fragment-only test program has no reason to carry one.
  bool writesColor = false;
  bool hasFragmentStatement = false;
  for (const auto& statement : program.statements) {
    if (statement.stage != ShaderStage::Fragment) {
      continue;
    }
    hasFragmentStatement = true;
    if (statement.kind == IRStatementKind::StoreOutput &&
        statement.dst.base < program.values.size() &&
        program.values[statement.dst.base].role == IRStageRole::FragmentOutput) {
      writesColor = true;
    }
  }
  if (hasFragmentStatement && !writesColor) {
    *error = "the fragment stage never stores the color output";
    return false;
  }
  return ValidateInterface(program.interface, error);
}

}  // namespace tgfx
