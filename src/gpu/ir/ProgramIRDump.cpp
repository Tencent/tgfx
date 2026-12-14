///////////////////////////////////////////////////////////////////////////////////////////////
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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/ProgramIRDump.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>
#include "core/utils/Log.h"
#include "gpu/SLType.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {
namespace {

const char* StageName(ShaderStage stage) {
  return stage == ShaderStage::Vertex ? "Vert" : "Frag";
}

const char* PrecisionName(Precision precision) {
  switch (precision) {
    case Precision::Default:
      return "Def";
    case Precision::Medium:
      return "Med";
    case Precision::High:
      return "High";
  }
  return "?";
}

const char* KindName(IRValueKind kind) {
  switch (kind) {
    case IRValueKind::Constant:
      return "Const";
    case IRValueKind::Attribute:
      return "Attr";
    case IRValueKind::Varying:
      return "Vary";
    case IRValueKind::Uniform:
      return "Unif";
    case IRValueKind::Sampler:
      return "Smp";
    case IRValueKind::Local:
      return "Local";
    case IRValueKind::Expr:
      return "Expr";
  }
  return "?";
}

const char* RoleName(IRStageRole role) {
  switch (role) {
    case IRStageRole::None:
      return "-";
    case IRStageRole::VertexPosition:
      return "VertexPosition";
    case IRStageRole::DestinationColor:
      return "DestinationColor";
    case IRStageRole::FragmentOutput:
      return "FragmentOutput";
  }
  return "?";
}

const char* StatementKindName(IRStatementKind kind) {
  switch (kind) {
    case IRStatementKind::Assign:
      return "Assign";
    case IRStatementKind::StoreOutput:
      return "StoreOutput";
    case IRStatementKind::Discard:
      return "Discard";
    case IRStatementKind::DiscardWhen:
      return "DiscardWhen";
    case IRStatementKind::BreakWhen:
      return "BreakWhen";
    case IRStatementKind::StoreVarying:
      return "StoreVarying";
    case IRStatementKind::ForLoopBegin:
      return "ForLoopBegin";
    case IRStatementKind::ForLoopEnd:
      return "ForLoopEnd";
    case IRStatementKind::IfBegin:
      return "IfBegin";
    case IRStatementKind::IfEnd:
      return "IfEnd";
  }
  return "?";
}

const char* ConditionOpName(IRConditionOp op) {
  switch (op) {
    case IRConditionOp::GreaterThanZero:
      return "GreaterThanZero";
    case IRConditionOp::Equal:
      return "Equal";
    case IRConditionOp::NotEqual:
      return "NotEqual";
    case IRConditionOp::LessEqual:
      return "LessEqual";
  }
  return "?";
}

const char* BinaryOpName(IRBinaryOp op) {
  switch (op) {
    case IRBinaryOp::Add:
      return "Add";
    case IRBinaryOp::Sub:
      return "Sub";
    case IRBinaryOp::Mul:
      return "Mul";
    case IRBinaryOp::Div:
      return "Div";
    case IRBinaryOp::Min:
      return "Min";
    case IRBinaryOp::Max:
      return "Max";
  }
  return "?";
}

std::string ValueRef(ValueID id) {
  return id == INVALID_VALUE_ID ? std::string("-") : "v" + std::to_string(id);
}

std::string LValueRef(const LValue& lvalue) {
  return ValueRef(lvalue.base) + "." + SwizzleText(lvalue.swizzle);
}

void AppendIds(std::string* out, const ExprArgView& ids) {
  *out += "[";
  for (size_t index = 0; index < ids.size(); ++index) {
    if (index > 0) {
      *out += " ";
    }
    *out += ValueRef(ids[index]);
  }
  *out += "]";
}

// One overload per payload type, so a payload this cannot take fails the compile: a new expression
// kind cannot slip past the dump unnoticed.
struct PayloadDumper {
  const ProgramIR& program;
  const IRExpr& expr;
  std::string* out = nullptr;

  void operator()(const FloatConstantData& data) const {
    char buffer[40] = {};
    std::snprintf(buffer, sizeof(buffer), "FloatConst bits=0x%08X", data.bits);
    *out += buffer;
  }

  void operator()(const IntConstantData& data) const {
    *out += "IntConst " + std::to_string(static_cast<int32_t>(data.bits));
  }

  void operator()(const SwizzleData& data) const {
    *out += "Swizzle " + SwizzleText(data.mask) + " ";
    AppendIds(out, ExprArgs(program, expr));
  }

  void operator()(const ConstructData&) const {
    *out += "Construct ";
    AppendIds(out, ExprArgs(program, expr));
  }

  void operator()(const BinaryData& data) const {
    *out += std::string("Binary ") + BinaryOpName(data.op) + " ";
    AppendIds(out, ExprArgs(program, expr));
  }

  void operator()(const CallData& data) const {
    const auto* desc = FindOperator(data.op);
    *out += "Call ";
    *out += desc != nullptr && desc->debugName != nullptr ? desc->debugName : "?";
    *out += " ";
    AppendIds(out, ExprArgs(program, expr));
  }

  void operator()(const SampleData& data) const {
    *out += std::string("Sample ") + SLTypeName(data.samplerType) + " ";
    AppendIds(out, ExprArgs(program, expr));
  }

  void operator()(const BuiltinData& data) const {
    *out += std::string("Builtin ") + (data.builtin == IRBuiltin::FragCoord ? "FragCoord" : "?");
  }

  void operator()(const ConvertData&) const {
    *out += "Convert ";
    AppendIds(out, ExprArgs(program, expr));
  }

  void operator()(const IndexData&) const {
    *out += "Index ";
    AppendIds(out, ExprArgs(program, expr));
  }
};

void AppendInterface(std::string* out, const InterfaceIR& interface) {
  *out += "interface\n";
  for (const auto& attribute : interface.attributes) {
    *out += "  attr loc=" + std::to_string(attribute.location) + " " + attribute.name + " " +
            SLTypeName(attribute.type) + " " + PrecisionName(attribute.precision) + " " +
            ValueRef(attribute.value) + "\n";
  }
  for (const auto& varying : interface.varyings) {
    *out += "  vary loc=" + std::to_string(varying.location) + " " + varying.name + " " +
            SLTypeName(varying.type) + " " + PrecisionName(varying.precision) +
            (varying.flat ? " flat" : "") + " " + ValueRef(varying.value) + "\n";
  }
  for (const auto& block : interface.uniformBlocks) {
    *out += "  block " + std::string(StageName(block.stage)) +
            " binding=" + std::to_string(block.binding) + " size=" + std::to_string(block.size) +
            " " + block.name + "\n";
  }
  for (const auto& uniform : interface.uniforms) {
    *out += "  unif " + uniform.name + " " + SLTypeName(uniform.type) + " " +
            StageName(uniform.stage) + " count=" + std::to_string(uniform.count) +
            " off=" + std::to_string(uniform.offset) + " size=" + std::to_string(uniform.size) +
            " stride=" + std::to_string(uniform.arrayStride) + " base=" + uniform.baseName +
            " owner=" +
            (uniform.owner == NO_UNIFORM_OWNER ? std::string("-") : std::to_string(uniform.owner)) +
            " " + ValueRef(uniform.value) + "\n";
  }
  for (const auto& sampler : interface.samplers) {
    *out += "  smp binding=" + std::to_string(sampler.binding) + " " + sampler.name + " " +
            SLTypeName(sampler.type) + " " + ValueRef(sampler.value) + "\n";
  }
}

void AppendValues(std::string* out, const std::vector<IRValue>& values) {
  *out += "values\n";
  for (const auto& value : values) {
    *out += "  " + ValueRef(value.id) + " " + SLTypeName(value.type) + " " +
            StageName(value.stage) + " " + KindName(value.kind) + " " +
            PrecisionName(value.precision) + " role=" + RoleName(value.role) +
            " scope=" + (value.scope == NO_SCOPE ? std::string("-") : std::to_string(value.scope)) +
            " def=" +
            (value.definingExpr == INVALID_EXPR_ID ? std::string("-")
                                                   : "e" + std::to_string(value.definingExpr)) +
            " name=" + value.debugName + "\n";
  }
}

void AppendExprs(std::string* out, const ProgramIR& program) {
  *out += "exprs\n";
  for (const auto& expr : program.exprs) {
    *out += "  e" + std::to_string(expr.id) + " " + SLTypeName(expr.type) + " ";
    VisitExpr(expr, PayloadDumper{program, expr, out});
    *out += "\n";
  }
}

void AppendStatements(std::string* out, const std::vector<IRStatement>& statements,
                      ShaderStage stage) {
  *out += std::string("statements (") + StageName(stage) + ")\n";
  for (size_t index = 0; index < statements.size(); ++index) {
    const auto& statement = statements[index];
    *out += "  s" + std::to_string(index) + " " + StageName(stage) + " " +
            StatementKindName(statement.kind);
    switch (statement.kind) {
      case IRStatementKind::Assign:
      case IRStatementKind::StoreOutput:
      case IRStatementKind::StoreVarying:
        *out += " dst=" + LValueRef(statement.dst) + " src=" + ValueRef(statement.src);
        break;
      case IRStatementKind::Discard:
        *out += " src=" + ValueRef(statement.src);
        break;
      case IRStatementKind::DiscardWhen:
      case IRStatementKind::BreakWhen:
      case IRStatementKind::IfBegin:
        *out += std::string(" op=") + ConditionOpName(statement.condOp) +
                " src=" + ValueRef(statement.src);
        if (statement.condOp != IRConditionOp::GreaterThanZero) {
          *out += " condRight=" + ValueRef(statement.condRight);
        }
        break;
      case IRStatementKind::ForLoopBegin:
        *out +=
            " init=" + ValueRef(statement.loopInit) + " bound=" + ValueRef(statement.loopBound) +
            " step=" + ValueRef(statement.loopStep) + " counter=" + ValueRef(statement.loopCounter);
        break;
      case IRStatementKind::ForLoopEnd:
      case IRStatementKind::IfEnd:
        break;
    }
    *out += "\n";
  }
}

}  // namespace

std::string DumpProgramIR(const ProgramIR& program) {
  std::string out = {};
  AppendInterface(&out, program.interface);
  AppendValues(&out, program.values);
  AppendExprs(&out, program);
  AppendStatements(&out, program.vertexStatements, ShaderStage::Vertex);
  AppendStatements(&out, program.fragmentStatements, ShaderStage::Fragment);
  return out;
}

}  // namespace tgfx
