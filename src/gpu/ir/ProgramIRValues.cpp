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
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/ProgramIRValues.h"
#include "gpu/ir/IRTypeRules.h"

namespace tgfx {
namespace {

bool CanAppend(size_t count) {
  return count < static_cast<size_t>(INVALID_VALUE_ID);
}

}  // namespace

ProgramIRValues::ProgramIRValues(ProgramIRState* state) : state(state) {
}

bool ProgramIRValues::CheckOperand(ValueID id, const char* what) {
  if (id == INVALID_VALUE_ID || id >= state->ir.values.size()) {
    state->Fail(std::string("the ") + what + " was asked for an unknown value");
    return false;
  }
  const auto& value = state->ir.values[id];
  if (value.kind == IRValueKind::Uniform) {
    const auto* uniform = state->ir.UniformOf(id);
    if (!uniform || uniform->count != 1) {
      state->Fail("a uniform array must be indexed before use");
      return false;
    }
  }
  // Every operand passes here, so this is where a varying learns that a stage reads it.
  NoteRead(id);
  // A node belongs to exactly one stage, and an attribute or a uniform exists in the interface of
  // the stage that declared it: reading any of them from the other stage would name something the
  // shader does not carry. A varying and a sampler serve both.
  const bool stageBound = value.kind == IRValueKind::Node || value.kind == IRValueKind::Attribute ||
                          value.kind == IRValueKind::Uniform;
  if (stageBound && value.stage != state->stage) {
    state->Fail(std::string("the ") + what + " reads the value " + state->Describe(id) +
                " outside the stage that defined it");
    return false;
  }
  if (value.scope == NO_SCOPE) {
    return true;
  }
  for (const auto open : state->openRegions) {
    if (open == value.scope) {
      return true;
    }
  }
  state->Fail(std::string("the ") + what + " reads the value " + state->Describe(id) +
              " outside the scope that defines it");
  return false;
}

bool ProgramIRValues::CheckType(ValueID id, SLType expected, const char* what) {
  if (!CheckOperand(id, what)) {
    return false;
  }
  if (state->ir.values[id].type != expected) {
    state->Fail(std::string("the ") + what + " must be " + SLTypeName(expected));
    return false;
  }
  return true;
}

void ProgramIRValues::NoteRead(ValueID id) {
  if (id < state->ir.values.size() && state->ir.values[id].kind == IRValueKind::Varying) {
    state->ir.values[id].flags |= VaryingRead;
  }
}

void ProgramIRValues::NoteUse(ValueID id) {
  if (id < state->ir.values.size()) {
    ++state->ir.values[id].uses;
  }
}

void ProgramIRValues::NoteFacts(StageIR& stage, uint32_t nodeIndex, const ValueID* operands,
                                size_t count) {
  auto& values = state->ir.values;
  const auto& node = stage.nodes[nodeIndex];
  for (size_t k = 0; k < count; ++k) {
    NoteUse(operands[k]);
  }
  // A result depends on a region when it is one of the variables a region writes (a loop argument,
  // a merge or a loop result) or reads one. The loop counter is left out: it keeps its value for
  // the whole iteration, so an expression that reads it may still print in place.
  const auto result = stage.results[nodeIndex];
  if (result != INVALID_VALUE_ID && result < values.size()) {
    uint8_t flag = node.kind == IRNodeKind::LoopCounter ? 0
                   : IsRegionValue(node.kind)           ? RegionDependent
                                                        : 0;
    for (size_t k = 0; k < count; ++k) {
      if (operands[k] < values.size()) {
        flag |= values[operands[k]].flags & RegionDependent;
      }
    }
    values[result].flags |= flag;
  }
  switch (node.kind) {
    case IRNodeKind::Call:
      stage.calls.push_back(nodeIndex);
      break;
    case IRNodeKind::StorePosition:
      stage.hasStorePosition = true;
      break;
    case IRNodeKind::ReadDestinationColor:
      stage.readsDestinationColor = true;
      break;
    default:
      break;
  }
}

bool ProgramIRValues::CheckConditionTest(IRConditionOp op, ValueID left, ValueID right,
                                         const char* what) {
  if (!CheckOperand(left, what)) {
    return false;
  }
  if (op == IRConditionOp::GreaterThanZero) {
    if (right != INVALID_VALUE_ID) {
      state->Fail("a greater-than-zero test takes no second operand");
      return false;
    }
    if (state->ir.values[left].type != SLType::Float) {
      state->Fail(std::string("a ") + what + " must be one float value");
      return false;
    }
    return true;
  }
  if (!CheckOperand(right, what)) {
    return false;
  }
  std::string error = {};
  if (!TypeCheckBranchTest(state->ir.values[left].type, state->ir.values[right].type, &error)) {
    state->Fail(std::move(error));
    return false;
  }
  return true;
}

uint32_t ProgramIRValues::AppendOperands(const ValueID* operands, size_t count) {
  auto& pool = state->stage == ShaderStage::Vertex ? state->ir.vertex.operandPool
                                                   : state->ir.fragment.operandPool;
  const auto offset = static_cast<uint32_t>(pool.size());
  if (count) {
    pool.insert(pool.end(), operands, operands + count);
  }
  return offset;
}

ValueID ProgramIRValues::AddValueNode(IRNodeKind kind, SLType type, const ValueID* operands,
                                      size_t count, uint32_t aux, Precision precision,
                                      std::string debugName) {
  if (state->Failed()) {
    return INVALID_VALUE_ID;
  }
  auto& stage = state->Stage();
  if (!CanAppend(stage.nodes.size()) || !CanAppend(state->ir.values.size())) {
    state->Fail("the IR value table is full");
    return INVALID_VALUE_ID;
  }
  if (count > UINT8_MAX) {
    state->Fail("a node carries more operands than one node can hold");
    return INVALID_VALUE_ID;
  }
  IRNode node = {};
  node.kind = kind;
  node.type = type;
  node.operandOffset = AppendOperands(operands, count);
  node.operandCount = static_cast<uint8_t>(count);
  node.aux = aux;
  const auto nodeIndex = static_cast<uint32_t>(stage.nodes.size());
  stage.nodes.push_back(node);
  IRValue value = {};
  value.type = type;
  value.precision = precision;
  value.kind = IRValueKind::Node;
  value.definition = nodeIndex;
  value.stage = state->stage;
  value.scope = state->Scope();
  const auto id = static_cast<ValueID>(state->ir.values.size());
  state->ir.values.push_back(value);
  stage.results.push_back(id);
  if (!debugName.empty()) {
    state->ir.debugNames.emplace_back(id, std::move(debugName));
  }
  NoteFacts(stage, nodeIndex, operands, count);
  return id;
}

ValueID ProgramIRValues::AddValueNode(IRNodeKind kind, SLType type,
                                      const std::vector<ValueID>& operands, uint32_t aux,
                                      Precision precision, std::string debugName) {
  return AddValueNode(kind, type, operands.data(), operands.size(), aux, precision,
                      std::move(debugName));
}

ValueID ProgramIRValues::AddValueNode(IRNodeKind kind, SLType type,
                                      std::initializer_list<ValueID> operands, uint32_t aux,
                                      Precision precision, std::string debugName) {
  return AddValueNode(kind, type, operands.begin(), operands.size(), aux, precision,
                      std::move(debugName));
}

uint32_t ProgramIRValues::AddConditionNode(IRNodeKind kind, IRConditionOp op, ValueID left,
                                           ValueID right,
                                           const std::vector<ValueID>& regionValues) {
  const auto aux = static_cast<uint32_t>(op);
  return op == IRConditionOp::GreaterThanZero
             ? AddEffectNode(kind, {left}, aux, regionValues)
             : AddEffectNode(kind, {left, right}, aux, regionValues);
}

uint32_t ProgramIRValues::AddEffectNode(IRNodeKind kind, std::initializer_list<ValueID> operands,
                                        uint32_t aux, const std::vector<ValueID>& regionValues) {
  const auto count = operands.size() + regionValues.size();
  auto& stage = state->Stage();
  if (!CanAppend(stage.nodes.size())) {
    state->Fail("the IR node table is full");
    return INVALID_NODE;
  }
  if (count > UINT8_MAX) {
    state->Fail("a node carries more operands than one node can hold");
    return INVALID_NODE;
  }
  IRNode node = {};
  node.kind = kind;
  node.operandOffset = AppendOperands(operands.begin(), operands.size());
  AppendOperands(regionValues.data(), regionValues.size());
  node.operandCount = static_cast<uint8_t>(count);
  node.aux = aux;
  const auto nodeIndex = static_cast<uint32_t>(stage.nodes.size());
  stage.nodes.push_back(node);
  stage.results.push_back(INVALID_VALUE_ID);
  NoteFacts(stage, nodeIndex, stage.operandPool.data() + node.operandOffset, count);
  return nodeIndex;
}

// ── Pure nodes ────────────────────────────────────────────────────────────────────────────────

bool ProgramIRValues::ConstantScopeIsOpen(uint32_t scope) const {
  if (scope == NO_SCOPE) {
    return true;
  }
  for (const auto open : state->openRegions) {
    if (open == scope) {
      return true;
    }
  }
  return false;
}

ValueID ProgramIRValues::CreateConstant(float value, Precision precision) {
  // A literal spells the same wherever it prints, so one value serves every occurrence while the
  // region that created it is still open: a value created inside a branch or a loop cannot reach a
  // reader outside it, so a request from another region mints a new one.
  const auto key = static_cast<uint64_t>(FloatBits(value)) |
                   (static_cast<uint64_t>(precision) << 40u) | (1ull << 44u) |
                   (state->stage == ShaderStage::Vertex ? 1ull << 48u : 0ull);
  const auto found = constants.find(key);
  if (found != constants.end() && ConstantScopeIsOpen(found->second.scope)) {
    return found->second.id;
  }
  const auto id =
      AddValueNode(IRNodeKind::ConstFloat, SLType::Float, {}, FloatBits(value), precision, {});
  constants[key] = {id, state->Scope()};
  return id;
}

ValueID ProgramIRValues::CreateIntConstant(int32_t value) {
  const auto key = static_cast<uint64_t>(static_cast<uint32_t>(value)) | (2ull << 44u) |
                   (state->stage == ShaderStage::Vertex ? 1ull << 48u : 0ull);
  const auto found = constants.find(key);
  if (found != constants.end() && ConstantScopeIsOpen(found->second.scope)) {
    return found->second.id;
  }
  const auto id = AddValueNode(IRNodeKind::ConstInt, SLType::Int, {}, static_cast<uint32_t>(value),
                               Precision::High, {});
  constants[key] = {id, state->Scope()};
  return id;
}

ValueID ProgramIRValues::CreateSwizzle(ValueID source, const SwizzleMask& mask,
                                       std::string debugName) {
  if (!CheckOperand(source, "swizzle")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSwizzle(state->ir.values[source].type, mask, &type, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  // A scalar has one component, so selecting it adds no node and nothing to print.
  if (mask.count == 1 && SLTypeComponentCount(state->ir.values[source].type) == 1) {
    return source;
  }
  if (SLTypeComponentCount(state->ir.values[source].type) == 1) {
    return CreateConstruct(type, std::vector<ValueID>(mask.count, source));
  }
  return AddValueNode(IRNodeKind::Swizzle, type, {source}, PackSwizzleMask(mask), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRValues::CreateSwizzle(ValueID source, std::string swizzle, std::string debugName) {
  SwizzleMask mask = {};
  if (!ParseSwizzleMask(swizzle, &mask)) {
    state->Fail("a swizzle spelling must select one to four components");
    return INVALID_VALUE_ID;
  }
  return CreateSwizzle(source, mask, std::move(debugName));
}

ValueID ProgramIRValues::CreateConstruct(SLType type, const std::vector<ValueID>& args) {
  std::vector<SLType> operandTypes = {};
  operandTypes.reserve(args.size());
  for (const auto argument : args) {
    if (!CheckOperand(argument, "construct operand")) {
      return INVALID_VALUE_ID;
    }
    operandTypes.push_back(state->ir.values[argument].type);
  }
  std::string error = {};
  if (!TypeCheckConstruct(type, operandTypes, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  if (args.size() == 1) {
    if (type == operandTypes.front()) {
      return args.front();
    }
    if (TypeWidth(operandTypes.front()) == 1 && SLTypeComponentCount(type) > 1) {
      return AddValueNode(IRNodeKind::Construct, type,
                          std::vector<ValueID>(SLTypeComponentCount(type), args.front()), 0,
                          Precision::High, {});
    }
  }
  return AddValueNode(IRNodeKind::Construct, type, args, 0, Precision::High, {});
}

ValueID ProgramIRValues::CreateBinary(IRBinaryOp op, ValueID left, ValueID right,
                                      std::string debugName) {
  if (!CheckOperand(left, "binary left operand") || !CheckOperand(right, "binary right operand")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckBinary(op, state->ir.values[left].type, state->ir.values[right].type, &type,
                       &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Binary, type, {left, right}, static_cast<uint32_t>(op),
                      Precision::High, std::move(debugName));
}

ValueID ProgramIRValues::CreateCall(OperatorID op, NodeOperands args, std::string debugName) {
  if (state->Failed()) {
    return INVALID_VALUE_ID;
  }
  const auto* desc = FindOperator(op);
  if (desc == nullptr) {
    state->Fail("a call names an operator the manifest does not carry");
    return INVALID_VALUE_ID;
  }
  // A vertex-stage operator's body is printed into the vertex shell alone and a fragment-stage
  // operator's into the fragment shell alone, so a call from the other stage would name a function
  // the shader does not carry. The check runs both ways.
  const bool vertexOperator = desc->stage == OperatorStage::Vertex;
  const auto expectedStage = vertexOperator ? ShaderStage::Vertex : ShaderStage::Fragment;
  if (state->stage != expectedStage) {
    state->Fail("the operator '" + std::string(desc->debugName) + "' belongs to the " +
                (vertexOperator ? "vertex" : "fragment") + " stage");
    return INVALID_VALUE_ID;
  }
  for (const auto argument : args) {
    if (!CheckOperand(argument, "call argument")) return INVALID_VALUE_ID;
  }
  std::string error = {};
  if (!TypeCheckCall(*desc, state->ir, args, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Call, desc->returnType, args.begin(), args.size(),
                      static_cast<uint32_t>(op), Precision::High, std::move(debugName));
}

ValueID ProgramIRValues::CreateBuiltin(IRBuiltin builtin) {
  if (builtin != IRBuiltin::FragCoord) {
    state->Fail("a builtin read names a builtin the IR does not carry");
    return INVALID_VALUE_ID;
  }
  if (state->stage != ShaderStage::Fragment) {
    state->Fail("a builtin read belongs to the fragment stage");
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Builtin, SLType::Float4, {}, static_cast<uint32_t>(builtin),
                      Precision::High, "gl_FragCoord");
}

ValueID ProgramIRValues::CreateTextureSample(ValueID sampler, ValueID coordinate,
                                             std::string debugName) {
  if (state->stage != ShaderStage::Fragment) {
    state->Fail("an implicit-lod texture read belongs to the fragment stage");
    return INVALID_VALUE_ID;
  }
  if (!CheckOperand(sampler, "texture read sampler") ||
      !CheckOperand(coordinate, "texture read coordinate")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSample(state->ir.values[sampler].type, state->ir.values[coordinate].type, &type,
                       &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Sample, type, {sampler, coordinate},
                      static_cast<uint32_t>(state->ir.values[sampler].type), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRValues::Index(ValueID array, ValueID index) {
  if (!CheckOperand(index, "array element index")) {
    return INVALID_VALUE_ID;
  }
  const auto* uniform = state->ir.UniformOf(array);
  if (uniform == nullptr || uniform->count < 2) {
    state->Fail("an array element reads a value that is not a uniform array");
    return INVALID_VALUE_ID;
  }
  if (uniform->stage != state->stage) {
    state->Fail("a uniform array cannot be indexed outside its declaring stage");
    return INVALID_VALUE_ID;
  }
  if (state->ir.values[index].type != SLType::Int) {
    state->Fail("an array index must be an int value");
    return INVALID_VALUE_ID;
  }
  // A compile-time index is checked here. A runtime one (a loop counter) cannot be, so the shader
  // reads whatever the loop bound allows.
  const auto* indexNode = state->ir.NodeOf(index);
  if (indexNode != nullptr && indexNode->kind == IRNodeKind::ConstInt) {
    if (indexNode->aux >= uniform->count) {
      state->Fail("an array element index is outside the uniform array");
      return INVALID_VALUE_ID;
    }
  }
  return AddValueNode(IRNodeKind::Index, uniform->type, {array, index}, 0, Precision::High, {});
}

ValueID ProgramIRValues::CreateConvert(ValueID source, SLType target) {
  if (!CheckOperand(source, "conversion source")) {
    return INVALID_VALUE_ID;
  }
  if (state->ir.values[source].type == target) {
    return source;
  }
  std::string error = {};
  if (!TypeCheckConvert(state->ir.values[source].type, target, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Convert, target, {source}, 0, Precision::High, {});
}

ValueID ProgramIRValues::ReadDestinationColor() {
  if (state->stage != ShaderStage::Fragment) {
    state->Fail("the framebuffer color belongs to the fragment stage");
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::ReadDestinationColor, SLType::Float4, {}, 0, Precision::High,
                      "tgfx_FragColor");
}

}  // namespace tgfx
