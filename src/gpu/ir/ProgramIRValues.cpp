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

/// Whether a value may still be read where the build stands: a value defined inside a branch or a
/// loop dies with that region, so a cached literal minted there cannot serve a later occurrence.
bool ReadableNow(const ProgramIRState* state, ValueID id) {
  const auto& value = state->ir.values[id];
  if (value.scope == NO_SCOPE) {
    return true;
  }
  for (const auto open : state->openRegions) {
    if (open == value.scope) {
      return true;
    }
  }
  return false;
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

void ProgramIRValues::NoteFacts(StageIR& stage, uint32_t nodeIndex, const ValueID* operands,
                                size_t count) {
  auto& values = state->ir.values;
  const auto& node = stage.nodes[nodeIndex];
  // The operands the text spells. A merge and a loop result name the variable their region
  // lowers to, a loop header only spells its bounds, and a loop end only the yields of the
  // arguments the body changed. Every other kind, a break included, spells all of them.
  size_t spelled = count;
  switch (node.kind) {
    case IRNodeKind::IfMerge:
    case IRNodeKind::LoopResult:
      spelled = 0;
      break;
    case IRNodeKind::ForBegin:
      spelled = count < LOOP_HEADER_FIXED_OPERANDS ? count : LOOP_HEADER_FIXED_OPERANDS;
      break;
    case IRNodeKind::ForEnd:
      for (size_t k = 0; k < count; ++k) {
        if (LoopYieldChanged(node, k)) {
          ++values[operands[k]].uses;
        }
      }
      spelled = 0;
      break;
    default:
      break;
  }
  for (size_t k = 0; k < spelled; ++k) {
    ++values[operands[k]].uses;
  }
  // A result depends on a region when it is one of the variables a region writes (a loop argument,
  // a merge or a loop result) or reads one. The loop counter is left out: it keeps its value for
  // the whole iteration, so an expression that reads it may still print in place.
  const auto result = stage.results[nodeIndex];
  if (result != INVALID_VALUE_ID) {
    uint8_t flag = node.kind == IRNodeKind::LoopCounter ? 0
                   : IsRegionValue(node.kind)           ? RegionDependent
                                                        : 0;
    for (size_t k = 0; k < count; ++k) {
      flag |= values[operands[k]].flags & RegionDependent;
    }
    values[result].flags |= flag;
  }
  switch (node.kind) {
    case IRNodeKind::Call:
      stage.calls.push_back(nodeIndex);
      break;
    case IRNodeKind::Sample:
      stage.samples.push_back(nodeIndex);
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
  pool.insert(pool.end(), operands, operands + count);
  return offset;
}

uint32_t ProgramIRValues::AppendOperands(const std::vector<ValueID>& operands) {
  return AppendOperands(operands.data(), operands.size());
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
  value.node = nodeIndex;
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

uint32_t ProgramIRValues::AddEffectNode(IRNodeKind kind, const ValueID* operands, size_t count,
                                        uint32_t aux) {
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
  node.operandOffset = AppendOperands(operands, count);
  node.operandCount = static_cast<uint8_t>(count);
  node.aux = aux;
  const auto nodeIndex = static_cast<uint32_t>(stage.nodes.size());
  stage.nodes.push_back(node);
  stage.results.push_back(INVALID_VALUE_ID);
  NoteFacts(stage, nodeIndex, operands, count);
  return nodeIndex;
}

uint32_t ProgramIRValues::AddEffectNode(IRNodeKind kind, const std::vector<ValueID>& operands,
                                        uint32_t aux) {
  return AddEffectNode(kind, operands.data(), operands.size(), aux);
}

uint32_t ProgramIRValues::AddEffectNode(IRNodeKind kind, std::initializer_list<ValueID> operands,
                                        uint32_t aux) {
  return AddEffectNode(kind, operands.begin(), operands.size(), aux);
}

// ── Pure nodes ────────────────────────────────────────────────────────────────────────────────

ValueID ProgramIRValues::CreateConstant(float value, Precision precision) {
  // A literal spells the same wherever it prints, so one value serves every occurrence that can
  // still read it: a literal first minted inside a branch or a loop is re-minted once that region
  // closed, because a value defined there cannot be read outside it.
  const auto key = static_cast<uint64_t>(FloatBits(value)) |
                   (static_cast<uint64_t>(precision) << 40u) | (1ull << 44u) |
                   (state->stage == ShaderStage::Vertex ? 1ull << 48u : 0ull);
  const auto found = constants.find(key);
  if (found != constants.end() && ReadableNow(state, found->second)) {
    return found->second;
  }
  const auto id =
      AddValueNode(IRNodeKind::ConstFloat, SLType::Float, {}, FloatBits(value), precision, {});
  constants[key] = id;
  return id;
}

ValueID ProgramIRValues::CreateIntConstant(int32_t value) {
  const auto key = static_cast<uint64_t>(static_cast<uint32_t>(value)) | (2ull << 44u) |
                   (state->stage == ShaderStage::Vertex ? 1ull << 48u : 0ull);
  const auto found = constants.find(key);
  if (found != constants.end() && ReadableNow(state, found->second)) {
    return found->second;
  }
  const auto id = AddValueNode(IRNodeKind::ConstInt, SLType::Int, {}, static_cast<uint32_t>(value),
                               Precision::High, {});
  constants[key] = id;
  return id;
}

ValueID ProgramIRValues::CreateBoolConstant(bool value) {
  const auto key = static_cast<uint64_t>(value ? 1u : 0u) | (3ull << 44u) |
                   (state->stage == ShaderStage::Vertex ? 1ull << 48u : 0ull);
  const auto found = constants.find(key);
  if (found != constants.end() && ReadableNow(state, found->second)) {
    return found->second;
  }
  const auto id =
      AddValueNode(IRNodeKind::ConstBool, SLType::Bool, {}, value ? 1u : 0u, Precision::High, {});
  constants[key] = id;
  return id;
}

ValueID ProgramIRValues::CreateUintConstant(uint32_t value) {
  const auto key = static_cast<uint64_t>(value) | (4ull << 44u) |
                   (state->stage == ShaderStage::Vertex ? 1ull << 48u : 0ull);
  const auto found = constants.find(key);
  if (found != constants.end() && ReadableNow(state, found->second)) {
    return found->second;
  }
  const auto id = AddValueNode(IRNodeKind::ConstInt, SLType::Uint, {}, value, Precision::High, {});
  constants[key] = id;
  return id;
}

ValueID ProgramIRValues::CreateCompare(IRCompareOp op, ValueID left, ValueID right) {
  if (!CheckOperand(left, "comparison left") || !CheckOperand(right, "comparison right")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckCompare(op, state->ir.values[left].type, state->ir.values[right].type, &type,
                        &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Compare, type, {left, right}, static_cast<uint32_t>(op),
                      Precision::High, {});
}

ValueID ProgramIRValues::CreateLogical(IRLogicalOp op, const std::vector<ValueID>& args) {
  std::vector<SLType> types = {};
  types.reserve(args.size());
  for (const auto argument : args) {
    if (!CheckOperand(argument, "connective operand")) {
      return INVALID_VALUE_ID;
    }
    types.push_back(state->ir.values[argument].type);
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckLogical(op, types, &type, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Logical, type, args, static_cast<uint32_t>(op), Precision::High,
                      {});
}

ValueID ProgramIRValues::CreateSwizzle(ValueID source, const SwizzleMask& mask,
                                       std::string debugName) {
  if (!CheckOperand(source, "swizzle")) {
    return INVALID_VALUE_ID;
  }
  // A scalar has one component, so selecting it adds no node and nothing to print.
  if (mask.count == 1 && SLTypeComponentCount(state->ir.values[source].type) == 1) {
    return source;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSwizzle(state->ir.values[source].type, mask, &type, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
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

ValueID ProgramIRValues::CreateDerivative(IRDerivativeOp op, ValueID operand) {
  if (!CheckOperand(operand, "derivative operand")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckDerivative(state->ir.values[operand].type, &type, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Derivative, type, {operand}, static_cast<uint32_t>(op),
                      Precision::High, {});
}

ValueID ProgramIRValues::CreateMath(IRMathOp op, const std::vector<ValueID>& args,
                                    std::string debugName) {
  std::vector<SLType> types = {};
  types.reserve(args.size());
  for (const auto argument : args) {
    if (!CheckOperand(argument, "math operand")) {
      return INVALID_VALUE_ID;
    }
    types.push_back(state->ir.values[argument].type);
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckMath(op, types, &type, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Math, type, args, static_cast<uint32_t>(op), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRValues::CreateCall(OperatorID op, const std::vector<ValueID>& args,
                                    std::string debugName) {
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
  std::vector<SLType> argTypes = {};
  argTypes.reserve(args.size());
  for (const auto argument : args) {
    if (!CheckOperand(argument, "call argument")) {
      return INVALID_VALUE_ID;
    }
    argTypes.push_back(state->ir.values[argument].type);
  }
  std::string error = {};
  if (!TypeCheckCall(*desc, argTypes, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Call, desc->returnType, args, static_cast<uint32_t>(op),
                      Precision::High, std::move(debugName));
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

ValueID ProgramIRValues::CreateTextureSampleLod(ValueID sampler, ValueID coordinate, ValueID level,
                                                std::string debugName) {
  if (!CheckOperand(sampler, "texture read sampler") ||
      !CheckOperand(coordinate, "texture read coordinate") ||
      !CheckOperand(level, "texture read level")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSampleLod(state->ir.values[sampler].type, state->ir.values[coordinate].type,
                          state->ir.values[level].type, &type, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::SampleLod, type, {sampler, coordinate, level},
                      static_cast<uint32_t>(state->ir.values[sampler].type), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRValues::CreateTextureFetch(ValueID sampler, ValueID coordinate, ValueID level,
                                            std::string debugName) {
  if (!CheckOperand(sampler, "texel read sampler") ||
      !CheckOperand(coordinate, "texel read coordinate") ||
      !CheckOperand(level, "texel read level")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckImageFetch(state->ir.values[sampler].type, state->ir.values[coordinate].type,
                           state->ir.values[level].type, &type, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::ImageFetch, type, {sampler, coordinate, level},
                      static_cast<uint32_t>(state->ir.values[sampler].type), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRValues::CreateTextureSize(ValueID sampler, ValueID level, std::string debugName) {
  if (!CheckOperand(sampler, "texture size sampler") ||
      !CheckOperand(level, "texture size level")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckTextureSize(state->ir.values[sampler].type, state->ir.values[level].type, &type,
                            &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::TextureSize, type, {sampler, level},
                      static_cast<uint32_t>(state->ir.values[sampler].type), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRValues::CreateTextureSampleGrad(ValueID sampler, ValueID coordinate, ValueID dPdx,
                                                 ValueID dPdy, std::string debugName) {
  if (!CheckOperand(sampler, "texture read sampler") ||
      !CheckOperand(coordinate, "texture read coordinate") ||
      !CheckOperand(dPdx, "texture read gradient") ||
      !CheckOperand(dPdy, "texture read gradient")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSampleGrad(state->ir.values[sampler].type, state->ir.values[coordinate].type,
                           state->ir.values[dPdx].type, state->ir.values[dPdy].type, &type,
                           &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::SampleGrad, type, {sampler, coordinate, dPdx, dPdy},
                      static_cast<uint32_t>(state->ir.values[sampler].type), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRValues::MatrixColumn(ValueID matrix, ValueID index) {
  if (!CheckOperand(matrix, "matrix column matrix") ||
      !CheckOperand(index, "matrix column index")) {
    return INVALID_VALUE_ID;
  }
  const auto type = state->ir.values[matrix].type;
  const auto dimension = SLTypeInfoOf(type).dimension;
  if (dimension == 0) {
    state->Fail("a matrix column reads a value that is not a matrix");
    return INVALID_VALUE_ID;
  }
  if (state->ir.values[index].type != SLType::Int) {
    state->Fail("a matrix column index must be an int value");
    return INVALID_VALUE_ID;
  }
  // Every backend reads a column of a value in hand by its position, so the index is a constant
  // one. A loop counter is refused here rather than reaching a backend that cannot express it.
  const auto* indexNode = state->ir.NodeOf(index);
  if (indexNode == nullptr || indexNode->kind != IRNodeKind::ConstInt ||
      indexNode->aux >= dimension) {
    state->Fail("a matrix column is read by a constant index inside the matrix");
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Index, VectorTypeOf(FamilyOf(type), dimension), {matrix, index},
                      0, Precision::High, {});
}

ValueID ProgramIRValues::Index(ValueID array, ValueID index) {
  if (!CheckOperand(array, "array element array") || !CheckOperand(index, "array element index")) {
    return INVALID_VALUE_ID;
  }
  const auto* uniform = state->UniformByValue(array);
  if (uniform == nullptr || uniform->count < 2) {
    state->Fail("an array element reads a value that is not a uniform array");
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
