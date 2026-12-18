/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied.  see the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/ProgramIRDump.h"
#include <cstdio>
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
    case Precision::High:
      return "High";
  }
  return "?";
}

const char* KindName(IRValueKind kind) {
  switch (kind) {
    case IRValueKind::Attribute:
      return "Attr";
    case IRValueKind::Varying:
      return "Vary";
    case IRValueKind::Uniform:
      return "Unif";
    case IRValueKind::Sampler:
      return "Smp";
    case IRValueKind::Node:
      return "Node";
  }
  return "?";
}

const char* NodeKindName(IRNodeKind kind) {
  switch (kind) {
    case IRNodeKind::ConstFloat:
      return "ConstFloat";
    case IRNodeKind::ConstInt:
      return "ConstInt";
    case IRNodeKind::Swizzle:
      return "Swizzle";
    case IRNodeKind::Construct:
      return "Construct";
    case IRNodeKind::Binary:
      return "Binary";
    case IRNodeKind::ConstBool:
      return "ConstBool";
    case IRNodeKind::Compare:
      return "Compare";
    case IRNodeKind::Logical:
      return "Logical";
    case IRNodeKind::Convert:
      return "Convert";
    case IRNodeKind::Call:
      return "Call";
    case IRNodeKind::Sample:
      return "Sample";
    case IRNodeKind::SampleLod:
      return "SampleLod";
    case IRNodeKind::ImageFetch:
      return "ImageFetch";
    case IRNodeKind::SampleGrad:
      return "SampleGrad";
    case IRNodeKind::TextureSize:
      return "TextureSize";
    case IRNodeKind::Builtin:
      return "Builtin";
    case IRNodeKind::Index:
      return "Index";
    case IRNodeKind::Math:
      return "Math";
    case IRNodeKind::Derivative:
      return "Derivative";
    case IRNodeKind::ReadDestinationColor:
      return "ReadDestinationColor";
    case IRNodeKind::LoopCounter:
      return "LoopCounter";
    case IRNodeKind::LoopArg:
      return "LoopArg";
    case IRNodeKind::IfMerge:
      return "IfMerge";
    case IRNodeKind::LoopResult:
      return "LoopResult";
    case IRNodeKind::StoreColorOutput:
      return "StoreColorOutput";
    case IRNodeKind::StorePosition:
      return "StorePosition";
    case IRNodeKind::StoreVarying:
      return "StoreVarying";
    case IRNodeKind::Discard:
      return "Discard";
    case IRNodeKind::DiscardWhen:
      return "DiscardWhen";
    case IRNodeKind::BreakWhen:
      return "BreakWhen";
    case IRNodeKind::IfBegin:
      return "IfBegin";
    case IRNodeKind::IfEnd:
      return "IfEnd";
    case IRNodeKind::ForBegin:
      return "ForBegin";
    case IRNodeKind::ForEnd:
      return "ForEnd";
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
    case IRBinaryOp::Rem:
      return "Rem";
    case IRBinaryOp::BitAnd:
      return "BitAnd";
    case IRBinaryOp::BitOr:
      return "BitOr";
    case IRBinaryOp::BitXor:
      return "BitXor";
    case IRBinaryOp::ShiftLeft:
      return "ShiftLeft";
    case IRBinaryOp::ShiftRight:
      return "ShiftRight";
  }
  return "?";
}

const char* CompareOpName(IRCompareOp op) {
  switch (op) {
    case IRCompareOp::Equal:
      return "Equal";
    case IRCompareOp::NotEqual:
      return "NotEqual";
    case IRCompareOp::Less:
      return "Less";
    case IRCompareOp::LessEqual:
      return "LessEqual";
    case IRCompareOp::Greater:
      return "Greater";
    case IRCompareOp::GreaterEqual:
      return "GreaterEqual";
  }
  return "?";
}

const char* LogicalOpName(IRLogicalOp op) {
  switch (op) {
    case IRLogicalOp::Not:
      return "Not";
    case IRLogicalOp::And:
      return "And";
    case IRLogicalOp::Or:
      return "Or";
  }
  return "?";
}

std::string ValueRef(ValueID id) {
  return id == INVALID_VALUE_ID ? std::string("-") : "v" + std::to_string(id);
}

/// The node's own fact, spelled for the kind that carries it.
std::string NodeFact(const IRNode& node) {
  char buffer[40] = {};
  switch (node.kind) {
    case IRNodeKind::ConstFloat:
      std::snprintf(buffer, sizeof(buffer), "bits=0x%08X", node.aux);
      return buffer;
    case IRNodeKind::ConstInt:
      return "value=" + std::to_string(static_cast<int32_t>(node.aux));
    case IRNodeKind::ConstBool:
      return node.aux != 0 ? "value=true" : "value=false";
    case IRNodeKind::Compare:
      return std::string("op=") + CompareOpName(static_cast<IRCompareOp>(node.aux));
    case IRNodeKind::Logical:
      return std::string("op=") + LogicalOpName(static_cast<IRLogicalOp>(node.aux));
    case IRNodeKind::Swizzle:
      return "mask=" + SwizzleText(UnpackSwizzleMask(node.aux));
    case IRNodeKind::Binary:
      return std::string("op=") + BinaryOpName(static_cast<IRBinaryOp>(node.aux));
    case IRNodeKind::Builtin:
      return static_cast<IRBuiltin>(node.aux) == IRBuiltin::FragCoord ? "builtin=FragCoord"
                                                                      : "builtin=?";
    case IRNodeKind::Call: {
      const auto* desc = FindOperator(static_cast<OperatorID>(node.aux));
      return std::string("operator=") +
             (desc != nullptr && desc->debugName != nullptr ? desc->debugName : "?");
    }
    case IRNodeKind::Sample:
      return std::string("sampler=") + SLTypeName(static_cast<SLType>(node.aux));
    case IRNodeKind::DiscardWhen:
    case IRNodeKind::BreakWhen:
    case IRNodeKind::IfBegin:
      return std::string("test=") + ConditionOpName(static_cast<IRConditionOp>(node.aux));
    case IRNodeKind::LoopResult:
      return "argument=" + std::to_string(node.aux);
    case IRNodeKind::ForEnd:
      std::snprintf(buffer, sizeof(buffer), "changed=0x%08X", node.aux);
      return buffer;
    default:
      return {};
  }
}

void AppendInterface(std::string* out, const ProgramIR& program) {
  const auto& interface = program.interface;
  *out += "interface\n";
  for (const auto& attribute : interface.attributes) {
    *out += "  attr loc=" + std::to_string(attribute.location) + " " + attribute.name + " " +
            SLTypeName(attribute.type) + " " + PrecisionName(attribute.precision) + " " +
            ValueRef(attribute.value) + "\n";
  }
  for (const auto& varying : interface.varyings) {
    *out += "  vary loc=" + std::to_string(varying.location) + " " + varying.name + " " +
            SLTypeName(varying.type) + " " + PrecisionName(varying.precision) +
            (varying.flat ? " flat" : "") +
            ((program.values[varying.value].flags & VaryingStored) != 0 ? " stored" : "") +
            ((program.values[varying.value].flags & VaryingRead) != 0 ? " read" : "") + " " +
            ValueRef(varying.value) + "\n";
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

void AppendValues(std::string* out, const ProgramIR& program) {
  *out += "values\n";
  for (size_t index = 0; index < program.values.size(); ++index) {
    const auto& value = program.values[index];
    const auto* name = program.DebugNameOf(static_cast<ValueID>(index));
    *out +=
        "  " + ValueRef(static_cast<ValueID>(index)) + " " + SLTypeName(value.type) + " " +
        StageName(value.stage) + " " + KindName(value.kind) + " " + PrecisionName(value.precision) +
        " scope=" + (value.scope == NO_SCOPE ? std::string("-") : std::to_string(value.scope)) +
        " node=" + (value.node == INVALID_NODE ? std::string("-") : std::to_string(value.node)) +
        " name=" + (name == nullptr ? std::string() : *name) + "\n";
  }
}

void AppendNodes(std::string* out, const ProgramIR& program, ShaderStage stage) {
  const auto& list = program.Stage(stage);
  *out += std::string("nodes (") + StageName(stage) + ")\n";
  for (size_t index = 0; index < list.nodes.size(); ++index) {
    const auto& node = list.nodes[index];
    *out +=
        "  n" + std::to_string(index) + " " + NodeKindName(node.kind) + " " + SLTypeName(node.type);
    const auto fact = NodeFact(node);
    if (!fact.empty()) {
      *out += " " + fact;
    }
    if (IsValueNode(node.kind) && node.temp != 0) {
      *out += " temp=" + std::to_string(node.temp);
    }
    const auto operands = OperandsOf(list, node);
    *out += " operands=[";
    for (size_t k = 0; k < operands.size(); ++k) {
      *out += (k == 0 ? "" : " ") + ValueRef(operands[k]);
    }
    *out += "]\n";
  }
}

}  // namespace

std::string DumpProgramIR(const ProgramIR& program) {
  std::string out = {};
  AppendInterface(&out, program);
  AppendValues(&out, program);
  AppendNodes(&out, program, ShaderStage::Vertex);
  AppendNodes(&out, program, ShaderStage::Fragment);
  return out;
}

}  // namespace tgfx
