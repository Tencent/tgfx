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

#include "gpu/ir/ProgramIRValidation.h"
#include <string>
#include "gpu/SLType.h"
#include "gpu/ir/IRTypeRules.h"

namespace tgfx {
namespace {

bool IsShellSpellable(SLType type) {
  return type != SLType::Void;
}

bool IsMatrixType(SLType type) {
  return type == SLType::Float2x2 || type == SLType::Float3x3 || type == SLType::Float4x4;
}

bool IsIntegerType(SLType type) {
  return type == SLType::Int || type == SLType::Int2 || type == SLType::Int3 ||
         type == SLType::Int4;
}

// The common IR is accepted by every backend only for the types they all lower. Half values and
// integer vectors have text spellings, but the SPIR-V route has no type for them, so a program
// carrying one would build on OpenGL and fail on Vulkan.
bool IsPortableValueType(SLType type) {
  switch (type) {
    case SLType::Half:
    case SLType::Half2:
    case SLType::Half3:
    case SLType::Half4:
    case SLType::Int2:
    case SLType::Int3:
    case SLType::Int4:
      return false;
    default:
      return true;
  }
}

bool ValidateInterface(const InterfaceIR& interface, std::string* error) {
  // Every declaration the shells print must carry a type they can spell. A shell used to fall back
  // to a vec4 when a spelling was missing, which produced a shader compiled against a type the
  // upload never wrote; rejecting the declaration here names it instead of hiding it.
  for (const auto& attribute : interface.attributes) {
    if (!IsShellSpellable(attribute.type)) {
      *error = "attribute '" + attribute.name + "' has no type a stage shell can spell";
      return false;
    }
    if (IsMatrixType(attribute.type)) {
      *error = "attribute '" + attribute.name + "' cannot carry a matrix";
      return false;
    }
  }
  for (const auto& varying : interface.varyings) {
    if (!IsShellSpellable(varying.type)) {
      *error = "varying '" + varying.name + "' has no type a stage shell can spell";
      return false;
    }
    if (IsMatrixType(varying.type)) {
      *error = "varying '" + varying.name + "' cannot carry a matrix";
      return false;
    }
    if (IsIntegerType(varying.type) && !varying.flat) {
      *error = "varying '" + varying.name + "' carries an integer and must be flat";
      return false;
    }
  }
  for (const auto& sampler : interface.samplers) {
    if (!IsShellSpellable(sampler.type)) {
      *error = "sampler '" + sampler.name + "' has no type a stage shell can spell";
      return false;
    }
  }
  // Half-typed attributes are rejected here instead of at print time: no printer can spell a
  // half vertex attribute, and a silent drop would lose the draw without a trace.
  for (const auto& attribute : interface.attributes) {
    if (attribute.type == SLType::Half || attribute.type == SLType::Half2 ||
        attribute.type == SLType::Half3 || attribute.type == SLType::Half4) {
      *error = "attribute '" + attribute.name + "' uses a Half type the printers cannot spell";
      return false;
    }
  }
  for (const auto& uniform : interface.uniforms) {
    if (!IsShellSpellable(uniform.type)) {
      *error = "uniform '" + uniform.name + "' has no type a stage shell can spell";
      return false;
    }
    if (uniform.type == SLType::Float2x2) {
      // CPU std140 gives every mat2 column a 16-byte stride (32 bytes total), while the shells lay
      // a float2x2 out with its native 8-byte column stride (16 bytes total), so the second column
      // and every member after it would read from different offsets. One program has to lay out
      // the same on every backend, so the declaration is refused rather than made
      // backend-dependent.
      *error = "uniform '" + uniform.name +
               "' is a mat2 whose std140 layout differs from Metal; declare it as a mat4 or as "
               "two vec4 columns";
      return false;
    }
  }
  return true;
}

bool ValidateValueTypes(const ProgramIR& program, std::string* error) {
  for (size_t index = 0; index < program.values.size(); ++index) {
    const auto& value = program.values[index];
    if (IsPortableValueType(value.type)) {
      continue;
    }
    const auto* name = program.DebugNameOf(static_cast<ValueID>(index));
    *error = "value '" + (name == nullptr ? std::to_string(index) : *name) + "' uses " +
             SLTypeName(value.type) + ", which the backends do not all lower";
    return false;
  }
  return true;
}

bool ValidateVaryings(const ProgramIR& program, std::string* error) {
  for (const auto& varying : program.interface.varyings) {
    const auto flags = program.values[varying.value].flags;
    if ((flags & VaryingRead) != 0 && (flags & VaryingStored) == 0) {
      *error = "the varying '" + varying.name + "' is read but no vertex node stores it";
      return false;
    }
  }
  return true;
}

const char* NodeKindName(IRNodeKind kind) {
  switch (kind) {
    case IRNodeKind::ConstFloat:
      return "a float constant";
    case IRNodeKind::ConstInt:
      return "an int constant";
    case IRNodeKind::Swizzle:
      return "a component selection";
    case IRNodeKind::Construct:
      return "a constructor";
    case IRNodeKind::Binary:
      return "a binary operation";
    case IRNodeKind::Convert:
      return "a conversion";
    case IRNodeKind::Call:
      return "a call";
    case IRNodeKind::Sample:
      return "a texture read";
    case IRNodeKind::Builtin:
      return "a builtin read";
    case IRNodeKind::Index:
      return "an array element";
    case IRNodeKind::ReadDestinationColor:
      return "the framebuffer color read";
    case IRNodeKind::LoopCounter:
      return "a loop counter";
    case IRNodeKind::LoopArg:
      return "a loop argument";
    case IRNodeKind::IfMerge:
      return "a branch merge";
    case IRNodeKind::LoopResult:
      return "a loop result";
    case IRNodeKind::StoreColorOutput:
      return "the color output store";
    case IRNodeKind::StorePosition:
      return "the clip-space position store";
    case IRNodeKind::StoreVarying:
      return "a varying store";
    case IRNodeKind::Discard:
      return "a discard";
    case IRNodeKind::DiscardWhen:
      return "a conditional discard";
    case IRNodeKind::BreakWhen:
      return "a conditional break";
    case IRNodeKind::IfBegin:
      return "a branch";
    case IRNodeKind::IfEnd:
      return "a branch end";
    case IRNodeKind::ForBegin:
      return "a loop";
    case IRNodeKind::ForEnd:
      return "a loop end";
  }
  return "a node";
}

std::string NodeLabel(size_t index, const IRNode& node) {
  return std::string(NodeKindName(node.kind)) + " (node " + std::to_string(index) + ")";
}

/// The region whose end node precedes the current node: a branch merge or a loop result may still
/// read what that one region left behind. `valid` is false for every other node, which reads only
/// the scopes that are still open.
struct ClosedRegion {
  bool valid = false;
  bool isLoop = false;
  size_t begin = 0;
  size_t end = 0;
};

/// Whether a value of the closed region may be read here. A branch merge carries the branch's own
/// scope; a loop result carries the loop's scope and, for a break that ran inside a nested branch,
/// any scope the loop opened.
bool ReadsClosedRegion(const IRNode& node, const ClosedRegion& closed, uint32_t scope) {
  if (!closed.valid) {
    return false;
  }
  if (node.kind == IRNodeKind::IfMerge) {
    return !closed.isLoop && scope == closed.begin;
  }
  if (node.kind == IRNodeKind::LoopResult) {
    return closed.isLoop && scope >= closed.begin && scope < closed.end;
  }
  return false;
}

/// Where a node's value counts as defined: the node itself, except a loop counter or a loop
/// argument, which belongs to the header that opens its region.
size_t DefinitionIndexOf(const StageIR& stage, size_t node) {
  const auto kind = stage.nodes[node].kind;
  if (kind != IRNodeKind::LoopCounter && kind != IRNodeKind::LoopArg) {
    return node;
  }
  while (stage.nodes[node].kind != IRNodeKind::ForBegin) {
    --node;
  }
  return node;
}

bool ValidateOperands(const ProgramIR& program, const StageIR& stage, ShaderStage which,
                      size_t index, const IRNode& node, const std::vector<size_t>& open,
                      const ClosedRegion& closed, std::string* error) {
  const auto operands = OperandsOf(stage, node);
  for (size_t k = 0; k < operands.size(); ++k) {
    const auto operand = operands[k];
    if (operand == INVALID_VALUE_ID || operand >= program.values.size()) {
      return Fail(error, NodeLabel(index, node) + " names a value the program does not carry");
    }
    const auto& value = program.values[operand];
    if (value.kind != IRValueKind::Node) {
      // An attribute and a uniform exist in the interface of the stage that declared them; a
      // varying and a sampler serve both.
      const bool stageBound =
          value.kind == IRValueKind::Attribute || value.kind == IRValueKind::Uniform;
      if (stageBound && value.stage != which) {
        return Fail(error, NodeLabel(index, node) + " reads an interface value of the other stage");
      }
      continue;
    }
    if (value.stage != which) {
      return Fail(error, NodeLabel(index, node) + " reads a value the other stage defines");
    }
    if (value.node == INVALID_NODE || value.node >= stage.nodes.size()) {
      return Fail(error, NodeLabel(index, node) + " reads a value the program does not define");
    }
    const auto definition = DefinitionIndexOf(stage, value.node);
    const auto definedByThisNode = definition == index;
    if (definition > index || (definedByThisNode && node.kind != IRNodeKind::ForBegin)) {
      return Fail(error, NodeLabel(index, node) + " reads a value before its definition");
    }
    if (value.scope == NO_SCOPE) {
      continue;
    }
    bool stillOpen = false;
    for (const auto begin : open) {
      stillOpen = stillOpen || begin == value.scope;
    }
    if (stillOpen || ReadsClosedRegion(node, closed, value.scope)) {
      continue;
    }
    return Fail(error, NodeLabel(index, node) + " reads a value outside the scope that defines it");
  }
  return true;
}

bool ValidateCondition(const ProgramIR& program, const StageIR& stage, size_t index,
                       const IRNode& node, size_t testCount, std::string* error) {
  const auto operands = OperandsOf(stage, node);
  if (operands.size() < testCount) {
    return Fail(error, NodeLabel(index, node) + " carries no test");
  }
  const auto op = static_cast<IRConditionOp>(node.aux);
  const auto left = operands[0];
  if (op == IRConditionOp::GreaterThanZero) {
    if (testCount != 1) {
      return Fail(error, NodeLabel(index, node) + " takes no second test operand");
    }
    if (program.values[left].type != SLType::Float) {
      return Fail(error, NodeLabel(index, node) + " must read one float value");
    }
    return true;
  }
  if (testCount != 2) {
    return Fail(error, NodeLabel(index, node) + " needs two test operands");
  }
  return TypeCheckBranchTest(program.values[left].type, program.values[operands[1]].type, error);
}

bool ValidateNodeShape(const ProgramIR& program, const StageIR& stage, ShaderStage which,
                       size_t index, const IRNode& node, std::vector<SLType>* scratch,
                       std::string* error) {
  const auto operands = OperandsOf(stage, node);
  // The label is built only when a check fails: a program that passes never pays for it.
  const auto fail = [&](const std::string& message) {
    return Fail(error, NodeLabel(index, node) + message);
  };
  switch (node.kind) {
    case IRNodeKind::ConstFloat:
      return node.type == SLType::Float ? true : fail(" is not a float");
    case IRNodeKind::ConstInt:
      return node.type == SLType::Int ? true : fail(" is not an int");
    case IRNodeKind::Swizzle: {
      if (operands.size() != 1) {
        return fail(" needs one operand");
      }
      SLType result = SLType::Void;
      std::string shapeError = {};
      if (SLTypeComponentCount(program.values[operands[0]].type) == 1) {
        return fail(" requires a normalized scalar swizzle");
      }
      if (!TypeCheckSwizzle(program.values[operands[0]].type, UnpackSwizzleMask(node.aux), &result,
                            &shapeError)) {
        return fail(" is not portable: " + shapeError);
      }
      return result == node.type ? true : fail(" has a type its operand cannot give");
    }
    case IRNodeKind::Construct: {
      scratch->clear();
      for (const auto operand : operands) {
        scratch->push_back(program.values[operand].type);
      }
      std::string shapeError = {};
      if (operands.size() == 1 &&
          (scratch->front() == node.type || SLTypeComponentCount(scratch->front()) == 1)) {
        return fail(" requires a normalized constructor");
      }
      if (!TypeCheckConstruct(node.type, *scratch, &shapeError)) {
        return fail(" is not portable: " + shapeError);
      }
      return true;
    }
    case IRNodeKind::Binary: {
      if (operands.size() != 2) {
        return fail(" needs two operands");
      }
      SLType result = SLType::Void;
      std::string shapeError = {};
      if (!TypeCheckBinary(static_cast<IRBinaryOp>(node.aux), program.values[operands[0]].type,
                           program.values[operands[1]].type, &result, &shapeError)) {
        return fail(" is not portable: " + shapeError);
      }
      return result == node.type ? true : fail(" has a type its operands cannot give");
    }
    case IRNodeKind::Convert: {
      if (operands.size() != 1) {
        return fail(" needs one operand");
      }
      std::string shapeError = {};
      if (!TypeCheckConvert(program.values[operands[0]].type, node.type, &shapeError)) {
        return fail(" is not portable: " + shapeError);
      }
      return true;
    }
    case IRNodeKind::Call: {
      const auto* desc = FindOperator(static_cast<OperatorID>(node.aux));
      if (desc == nullptr) {
        return fail(" names an operator the manifest does not carry");
      }
      scratch->clear();
      for (const auto operand : operands) {
        scratch->push_back(program.values[operand].type);
      }
      std::string shapeError = {};
      if (!TypeCheckCall(*desc, *scratch, &shapeError)) {
        return fail(" is not portable: " + shapeError);
      }
      if (node.type != desc->returnType) {
        return fail(" has a type the operator does not return");
      }
      const auto expected =
          desc->stage == OperatorStage::Vertex ? ShaderStage::Vertex : ShaderStage::Fragment;
      return expected == which ? true : fail(" belongs to the other stage");
    }
    case IRNodeKind::Sample: {
      if (operands.size() != 2) {
        return fail(" needs a sampler and a coordinate");
      }
      SLType result = SLType::Void;
      std::string shapeError = {};
      if (!TypeCheckSample(program.values[operands[0]].type, program.values[operands[1]].type,
                           &result, &shapeError)) {
        return fail(" is not portable: " + shapeError);
      }
      if (static_cast<uint32_t>(program.values[operands[0]].type) != node.aux) {
        return fail(" records a sampler type its sampler does not have");
      }
      return result == node.type ? true : fail(" has a type its sampler cannot give");
    }
    case IRNodeKind::Builtin:
      if (which != ShaderStage::Fragment) {
        return fail(" belongs to the fragment stage");
      }
      return node.type == SLType::Float4 ? true : fail(" is not a float4");
    case IRNodeKind::Index: {
      if (operands.size() != 2) {
        return fail(" needs an array and an index");
      }
      const auto& array = program.values[operands[0]];
      if (array.kind != IRValueKind::Uniform) {
        return fail(" reads a value that is not a uniform array");
      }
      if (program.values[operands[1]].type != SLType::Int) {
        return fail(" needs an int index");
      }
      return true;
    }
    case IRNodeKind::ReadDestinationColor:
      if (which != ShaderStage::Fragment) {
        return fail(" belongs to the fragment stage");
      }
      return node.type == SLType::Float4 ? true : fail(" is not a float4");
    case IRNodeKind::LoopCounter:
      return node.type == SLType::Int ? true : fail(" is not an int");
    case IRNodeKind::LoopArg:
      if (operands.size() != 1) {
        return fail(" needs one initial value");
      }
      return program.values[operands[0]].type == node.type
                 ? true
                 : fail(" has a type its initial value does not have");
    case IRNodeKind::IfMerge:
      if (operands.size() != 2) {
        return fail(" needs the value outside and inside the branch");
      }
      for (const auto operand : operands) {
        if (program.values[operand].type != node.type) {
          return fail(" has a type one of its sides does not have");
        }
      }
      return true;
    case IRNodeKind::LoopResult:
      if (operands.size() < 2) {
        return fail(" needs an initial value and a yield");
      }
      for (const auto operand : operands) {
        if (program.values[operand].type != node.type) {
          return fail(" has a type one of its paths does not have");
        }
      }
      return true;
    case IRNodeKind::StoreColorOutput:
      if (which != ShaderStage::Fragment) {
        return fail(" belongs to the fragment stage");
      }
      if (operands.size() != 1 || program.values[operands[0]].type != SLType::Float4) {
        return fail(" needs one float4");
      }
      return true;
    case IRNodeKind::StorePosition:
      if (which != ShaderStage::Vertex) {
        return fail(" belongs to the vertex stage");
      }
      if (operands.size() != 1 || program.values[operands[0]].type != SLType::Float4) {
        return fail(" needs one float4");
      }
      return true;
    case IRNodeKind::StoreVarying:
      if (which != ShaderStage::Vertex) {
        return fail(" belongs to the vertex stage");
      }
      if (operands.size() != 2 || program.values[operands[0]].kind != IRValueKind::Varying ||
          program.values[operands[0]].type != program.values[operands[1]].type) {
        return fail(" needs a varying and a value of its type");
      }
      return true;
    case IRNodeKind::Discard:
      if (which != ShaderStage::Fragment) {
        return fail(" belongs to the fragment stage");
      }
      if (operands.size() != 1 || (program.values[operands[0]].type != SLType::Float3 &&
                                   program.values[operands[0]].type != SLType::Float4)) {
        return fail(" needs a three or four component float value");
      }
      return true;
    case IRNodeKind::DiscardWhen:
      if (which != ShaderStage::Fragment) {
        return fail(" belongs to the fragment stage");
      }
      return ValidateCondition(program, stage, index, node, ConditionOperandCount(node), error);
    case IRNodeKind::BreakWhen:
      return ValidateCondition(program, stage, index, node, ConditionOperandCount(node), error);
    case IRNodeKind::IfBegin:
      return ValidateCondition(program, stage, index, node, ConditionOperandCount(node), error);
    case IRNodeKind::ForBegin: {
      if (operands.size() < LOOP_HEADER_FIXED_OPERANDS) {
        return fail(" needs an initial value, a bound and a step");
      }
      for (size_t k = 0; k < LOOP_HEADER_FIXED_OPERANDS; ++k) {
        if (program.values[operands[k]].type != SLType::Int) {
          return fail(" needs int bounds");
        }
      }
      const auto* step = program.NodeOf(operands[2]);
      if (step == nullptr || step->kind != IRNodeKind::ConstInt || step->aux == 0 ||
          (step->aux & 0x80000000u) != 0) {
        return fail(" needs a positive int step");
      }
      for (size_t k = 3; k < operands.size(); ++k) {
        const auto* arg = program.NodeOf(operands[k]);
        if (arg == nullptr || arg->kind != IRNodeKind::LoopArg) {
          return fail(" carries an argument that is not a loop argument");
        }
      }
      return true;
    }
    case IRNodeKind::IfEnd:
    case IRNodeKind::ForEnd:
      return true;
  }
  return true;
}

bool ValidateStage(const ProgramIR& program, ShaderStage which, std::string* error) {
  const auto& stage = program.Stage(which);
  std::vector<size_t> open = {};
  ClosedRegion closed = {};
  // One type list serves every node: a constructor or a call would otherwise allocate its own.
  std::vector<SLType> scratch = {};
  for (size_t index = 0; index < stage.nodes.size(); ++index) {
    const auto& node = stage.nodes[index];
    // A header reads the arguments of the region it opens, so the region is open while its own
    // operands are checked.
    const bool opensRegion = node.kind == IRNodeKind::IfBegin || node.kind == IRNodeKind::ForBegin;
    if (opensRegion) {
      open.push_back(index);
    }
    // A merge or a loop result continues the region its end node closed, and only that region; any
    // other node ends the chain.
    const bool continuesRegion =
        closed.valid && ((node.kind == IRNodeKind::IfMerge && !closed.isLoop) ||
                         (node.kind == IRNodeKind::LoopResult && closed.isLoop));
    if (!continuesRegion) {
      if (node.kind == IRNodeKind::IfMerge || node.kind == IRNodeKind::LoopResult) {
        return Fail(error, NodeLabel(index, node) + " does not follow the end of its region");
      }
      closed = {};
    }
    if (!ValidateOperands(program, stage, which, index, node, open, closed, error)) {
      return false;
    }
    if (!ValidateNodeShape(program, stage, which, index, node, &scratch, error)) {
      return false;
    }
    switch (node.kind) {
      case IRNodeKind::IfBegin:
      case IRNodeKind::ForBegin:
        break;
      case IRNodeKind::IfEnd: {
        if (open.empty() || stage.nodes[open.back()].kind != IRNodeKind::IfBegin) {
          return Fail(error, NodeLabel(index, node) + " has no matching begin");
        }
        const auto& begin = stage.nodes[open.back()];
        const auto testCount = ConditionOperandCount(begin);
        if (OperandsOf(stage, node).size() + testCount != OperandsOf(stage, begin).size()) {
          return Fail(error,
                      NodeLabel(index, node) + " does not match the merges its branch opened");
        }
        closed.valid = true;
        closed.isLoop = false;
        closed.begin = open.back();
        closed.end = index;
        open.pop_back();
        break;
      }
      case IRNodeKind::ForEnd: {
        if (open.empty() || stage.nodes[open.back()].kind != IRNodeKind::ForBegin) {
          return Fail(error, NodeLabel(index, node) + " has no matching begin");
        }
        const auto& begin = stage.nodes[open.back()];
        const auto arguments = LoopArgumentCount(begin);
        if (OperandsOf(stage, node).size() != arguments) {
          return Fail(error,
                      NodeLabel(index, node) + " does not yield one value per loop argument");
        }
        if (node.aux >> arguments != 0) {
          return Fail(error, NodeLabel(index, node) + " marks an argument the loop does not carry");
        }
        closed.valid = true;
        closed.isLoop = true;
        closed.begin = open.back();
        closed.end = index;
        open.pop_back();
        break;
      }
      case IRNodeKind::BreakWhen: {
        size_t loop = open.size();
        while (loop > 0 && stage.nodes[open[loop - 1]].kind != IRNodeKind::ForBegin) {
          --loop;
        }
        if (loop == 0) {
          return Fail(error, NodeLabel(index, node) + " has no open loop to leave");
        }
        const auto& begin = stage.nodes[open[loop - 1]];
        if (OperandsOf(stage, node).size() !=
            ConditionOperandCount(node) + LoopArgumentCount(begin)) {
          return Fail(error,
                      NodeLabel(index, node) + " does not leave one value per loop argument");
        }
        break;
      }
      default:
        break;
    }
  }
  if (!open.empty()) {
    const auto& begin = stage.nodes[open.back()];
    return Fail(error, NodeLabel(open.back(), begin) + " has no matching end");
  }
  return true;
}

bool NeedsUniformExecution(const IRNode& node) {
  if (node.kind == IRNodeKind::Sample) {
    return true;
  }
  if (node.kind != IRNodeKind::Call) {
    return false;
  }
  auto desc = FindOperator(static_cast<OperatorID>(node.aux));
  return !desc || desc->requiresUniformExecution;
}

/// Whether every operand of the node is uniform. The table is filled in definition order, so an
/// operand is known before the node that reads it.
bool OperandsAreUniform(const StageIR& stage, const IRNode& node,
                        const std::vector<uint8_t>& uniform) {
  for (const auto operand : OperandsOf(stage, node)) {
    if (operand == INVALID_VALUE_ID || operand >= uniform.size() || uniform[operand] == 0) {
      return false;
    }
  }
  return true;
}

/// Whether the test a conditional node spells first is uniform.
bool TestIsUniform(const StageIR& stage, const IRNode& node, const std::vector<uint8_t>& uniform) {
  const auto operands = OperandsOf(stage, node);
  const auto testCount = ConditionOperandCount(node);
  if (operands.size() < testCount) {
    return false;
  }
  for (size_t k = 0; k < testCount; ++k) {
    const auto operand = operands[k];
    if (operand == INVALID_VALUE_ID || operand >= uniform.size() || uniform[operand] == 0) {
      return false;
    }
  }
  return true;
}

/// Whether the node's result is the same for every invocation: a constant, or an expression over
/// values that are. A loop counter follows the loop it belongs to; a varying, a builtin, a texture
/// read and a derivative may differ per fragment, so they are not. An operator call is uniform when
/// its arguments are and it passes no sampler: a module that samples reads the texture per fragment.
bool ResultIsUniform(const StageIR& stage, const IRNode& node, const std::vector<uint8_t>& uniform,
                     bool enclosingUniform) {
  switch (node.kind) {
    case IRNodeKind::ConstFloat:
    case IRNodeKind::ConstInt:
      return true;
    case IRNodeKind::Swizzle:
    case IRNodeKind::Construct:
    case IRNodeKind::Binary:
    case IRNodeKind::Convert:
    case IRNodeKind::Index:
    case IRNodeKind::LoopArg:
    case IRNodeKind::IfMerge:
    case IRNodeKind::LoopResult:
      return OperandsAreUniform(stage, node, uniform);
    case IRNodeKind::Call: {
      auto desc = FindOperator(static_cast<OperatorID>(node.aux));
      return desc && !desc->resultMayVary && OperandsAreUniform(stage, node, uniform);
    }
    case IRNodeKind::LoopCounter:
      return enclosingUniform;
    default:
      return false;
  }
}

/// Whether a loop header's initial value and bound are uniform. The step is a constant the shape
/// check already requires, so the two bounds are what can make the body non-uniform.
bool LoopBoundsAreUniform(const StageIR& stage, const IRNode& node,
                          const std::vector<uint8_t>& uniform) {
  const auto operands = OperandsOf(stage, node);
  if (operands.size() < LOOP_HEADER_FIXED_OPERANDS) {
    return false;
  }
  for (size_t k = 0; k < LOOP_HEADER_FIXED_OPERANDS; ++k) {
    const auto operand = operands[k];
    if (operand == INVALID_VALUE_ID || operand >= uniform.size() || uniform[operand] == 0) {
      return false;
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
  // A fragment stage that carries nodes but never writes the color output assembles into a draw
  // that produces nothing, and no later pass can tell that apart from an intended no-op. A stage
  // with no node at all is a vertex-only program, which stays legal.
  const auto& fragment = program.Stage(ShaderStage::Fragment);
  bool writesColor = false;
  for (const auto& node : fragment.nodes) {
    writesColor = writesColor || node.kind == IRNodeKind::StoreColorOutput;
  }
  if (!fragment.nodes.empty() && !writesColor) {
    *error = "the fragment stage never stores the color output";
    return false;
  }
  if (!ValidateInterface(program.interface, error)) {
    return false;
  }
  if (!ValidateValueTypes(program, error)) {
    return false;
  }
  if (!ValidateVaryings(program, error)) {
    return false;
  }
  return ValidateStage(program, ShaderStage::Vertex, error) &&
         ValidateStage(program, ShaderStage::Fragment, error);
}

bool ValidateUniformControlFlow(const ProgramIR& program, std::string* error) {
  if (error == nullptr) {
    return false;
  }
  error->clear();
  for (const auto which : {ShaderStage::Vertex, ShaderStage::Fragment}) {
    const auto& stage = program.Stage(which);
    // A back edge may change an argument or the set of active invocations. Start optimistic
    // and only remove uniformity. Revisit earlier reads when a loop loses uniformity.
    std::vector<uint8_t> uniform(program.values.size(), 0);
    for (size_t i = 0; i < uniform.size(); ++i) {
      auto kind = program.values[i].kind;
      uniform[i] = kind == IRValueKind::Node || kind == IRValueKind::Uniform;
    }
    std::vector<uint8_t> divergent(stage.nodes.size(), 0);
    std::vector<size_t> stack;
    bool changed;
    do {
      changed = false;
      bool active = true;
      bool merged = true;
      bool discarded = false;
      for (size_t i = 0; i < stage.nodes.size(); ++i) {
        const auto& node = stage.nodes[i];
        auto id = stage.results[i];
        if (id != INVALID_VALUE_ID && uniform[id]) {
          bool join = node.kind == IRNodeKind::IfMerge || node.kind == IRNodeKind::LoopResult;
          if ((join && !merged) || !ResultIsUniform(stage, node, uniform, active)) {
            uniform[id] = 0;
          }
        }
        if ((!active || discarded) && NeedsUniformExecution(node)) {
          std::string where = " after a divergent discard";
          for (auto begin : stack) {
            if (!divergent[begin]) {
              continue;
            }
            auto& header = stage.nodes[begin];
            where = header.kind == IRNodeKind::IfBegin ? " inside a branch"
                    : LoopBoundsAreUniform(stage, header, uniform)
                        ? " inside a loop with a divergent break"
                        : " inside a loop whose bounds are not uniform";
            break;
          }
          return Fail(error, NodeLabel(i, node) + " requires uniform execution" + where);
        }
        switch (node.kind) {
          case IRNodeKind::IfBegin:
          case IRNodeKind::ForBegin: {
            bool test = node.kind == IRNodeKind::IfBegin
                            ? TestIsUniform(stage, node, uniform)
                            : LoopBoundsAreUniform(stage, node, uniform);
            divergent[i] |= !active || !test;
            stack.push_back(i);
            active = !divergent[i];
            break;
          }
          case IRNodeKind::BreakWhen:
          case IRNodeKind::Discard:
          case IRNodeKind::DiscardWhen: {
            bool disc = node.kind != IRNodeKind::BreakWhen;
            bool test = node.kind == IRNodeKind::Discard ? OperandsAreUniform(stage, node, uniform)
                                                         : TestIsUniform(stage, node, uniform);
            if (active && test) {
              break;
            }
            discarded |= disc;
            for (auto iter = stack.rbegin(); iter != stack.rend(); ++iter) {
              if (stage.nodes[*iter].kind != IRNodeKind::ForBegin) {
                continue;
              }
              if (!divergent[*iter]) {
                divergent[*iter] = 1;
                changed = true;
              }
              if (!disc) {
                break;
              }
            }
            break;
          }
          case IRNodeKind::IfEnd:
          case IRNodeKind::ForEnd: {
            if (stack.empty()) {
              return Fail(error, "unmatched region end");
            }
            auto begin = stack.back();
            stack.pop_back();
            merged = !divergent[begin];
            active = stack.empty() || !divergent[stack.back()];
            if (node.kind == IRNodeKind::ForEnd) {
              auto header = OperandsOf(stage, stage.nodes[begin]);
              auto yields = OperandsOf(stage, node);
              for (size_t k = 0; k < yields.size(); ++k) {
                auto arg = header[LOOP_HEADER_FIXED_OPERANDS + k];
                if (uniform[arg] && !uniform[yields[k]]) {
                  uniform[arg] = 0;
                  changed = true;
                }
              }
            }
            break;
          }
          default:
            break;
        }
      }
      if (!stack.empty()) {
        return Fail(error, "unclosed region");
      }
    } while (changed);
  }
  return true;
}

}  // namespace tgfx
