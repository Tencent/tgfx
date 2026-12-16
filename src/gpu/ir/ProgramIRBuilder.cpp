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

#include "gpu/ir/ProgramIRBuilder.h"
#include <algorithm>
#include <limits>
#include "gpu/ShaderBindingContract.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/IRTypeRules.h"

namespace tgfx {
namespace {

// A loop carries at most this many slot arguments: ForEnd records which of them changed in a bit
// mask, and a branch's merge list travels in IfBegin's operand pool.
constexpr size_t MAX_LOOP_ARGUMENTS = 31;

bool CanAppend(size_t count) {
  return count < static_cast<size_t>(INVALID_VALUE_ID);
}

bool IsSamplerType(SLType type) {
  return type == SLType::Texture2DSampler || type == SLType::TextureExternalSampler ||
         type == SLType::Texture2DRectSampler;
}

std::string SlotLabel(const std::string& debugName, uint32_t slot) {
  return debugName.empty() ? "slot " + std::to_string(slot) : "the slot '" + debugName + "'";
}

}  // namespace

void ProgramIRBuilder::ReportMissing(const char* what) {
  MarkFailed(std::string("the IR emitter is missing its ") + what);
}

std::string ProgramIRBuilder::DescribeValue(ValueID id) const {
  if (id >= ir.values.size()) {
    return "#" + std::to_string(id);
  }
  const auto* name = ir.DebugNameOf(id);
  return name == nullptr ? "#" + std::to_string(id) : "'" + *name + "'";
}

uint32_t ProgramIRBuilder::CurrentScope() const {
  return openRegions.empty() ? NO_SCOPE : openRegions.back();
}

bool ProgramIRBuilder::CheckOperand(ValueID id, const char* what) {
  if (id == INVALID_VALUE_ID || id >= ir.values.size()) {
    MarkFailed(std::string("the ") + what + " was asked for an unknown value");
    return false;
  }
  const auto& value = ir.values[id];
  // Every operand passes here, so this is where a varying learns that a stage reads it.
  NoteRead(id);
  // A node belongs to exactly one stage, and an attribute or a uniform exists in the interface of
  // the stage that declared it: reading any of them from the other stage would name something the
  // shader does not carry. A varying and a sampler serve both.
  const bool stageBound = value.kind == IRValueKind::Node || value.kind == IRValueKind::Attribute ||
                          value.kind == IRValueKind::Uniform;
  if (stageBound && value.stage != currentStage) {
    MarkFailed(std::string("the ") + what + " reads the value " + DescribeValue(id) +
               " outside the stage that defined it");
    return false;
  }
  if (value.scope == NO_SCOPE) {
    return true;
  }
  for (const auto open : openRegions) {
    if (open == value.scope) {
      return true;
    }
  }
  MarkFailed(std::string("the ") + what + " reads the value " + DescribeValue(id) +
             " outside the block that defines it");
  return false;
}

bool ProgramIRBuilder::CheckType(ValueID id, SLType expected, const char* what) {
  if (!CheckOperand(id, what)) {
    return false;
  }
  if (ir.values[id].type != expected) {
    MarkFailed(std::string("the ") + what + " must be " + SLTypeName(expected));
    return false;
  }
  return true;
}

void ProgramIRBuilder::NoteRead(ValueID id) {
  if (id < ir.values.size() && ir.values[id].kind == IRValueKind::Varying) {
    ir.values[id].flags |= VaryingRead;
  }
}

void ProgramIRBuilder::NoteFacts(StageIR& stage, uint32_t nodeIndex, const ValueID* operands,
                                 size_t count) {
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
          ++ir.values[operands[k]].uses;
        }
      }
      spelled = 0;
      break;
    default:
      break;
  }
  for (size_t k = 0; k < spelled; ++k) {
    ++ir.values[operands[k]].uses;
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
      flag |= ir.values[operands[k]].flags & RegionDependent;
    }
    ir.values[result].flags |= flag;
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

bool ProgramIRBuilder::CheckConditionTest(IRConditionOp op, ValueID left, ValueID right,
                                          const char* what) {
  if (!CheckOperand(left, what)) {
    return false;
  }
  if (op == IRConditionOp::GreaterThanZero) {
    if (right != INVALID_VALUE_ID) {
      MarkFailed("a greater-than-zero test takes no second operand");
      return false;
    }
    if (ir.values[left].type != SLType::Float) {
      MarkFailed(std::string("a ") + what + " must be one float value");
      return false;
    }
    return true;
  }
  if (!CheckOperand(right, what)) {
    return false;
  }
  std::string error = {};
  if (!TypeCheckBranchTest(ir.values[left].type, ir.values[right].type, &error)) {
    MarkFailed(std::move(error));
    return false;
  }
  return true;
}

uint32_t ProgramIRBuilder::AppendOperands(const ValueID* operands, size_t count) {
  auto& pool =
      currentStage == ShaderStage::Vertex ? ir.vertex.operandPool : ir.fragment.operandPool;
  const auto offset = static_cast<uint32_t>(pool.size());
  pool.insert(pool.end(), operands, operands + count);
  return offset;
}

uint32_t ProgramIRBuilder::AppendOperands(const std::vector<ValueID>& operands) {
  return AppendOperands(operands.data(), operands.size());
}

ValueID ProgramIRBuilder::AddValueNode(IRNodeKind kind, SLType type, const ValueID* operands,
                                       size_t count, uint32_t aux, Precision precision,
                                       std::string debugName) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  auto& stage = currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment;
  if (!CanAppend(stage.nodes.size()) || !CanAppend(ir.values.size())) {
    MarkFailed("the IR value table is full");
    return INVALID_VALUE_ID;
  }
  if (count > UINT8_MAX) {
    MarkFailed("a node carries more operands than one node can hold");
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
  value.stage = currentStage;
  value.scope = CurrentScope();
  const auto id = static_cast<ValueID>(ir.values.size());
  ir.values.push_back(value);
  stage.results.push_back(id);
  if (!debugName.empty()) {
    ir.debugNames.emplace_back(id, std::move(debugName));
  }
  NoteFacts(stage, nodeIndex, operands, count);
  return id;
}

ValueID ProgramIRBuilder::AddValueNode(IRNodeKind kind, SLType type,
                                       const std::vector<ValueID>& operands, uint32_t aux,
                                       Precision precision, std::string debugName) {
  return AddValueNode(kind, type, operands.data(), operands.size(), aux, precision,
                      std::move(debugName));
}

ValueID ProgramIRBuilder::AddValueNode(IRNodeKind kind, SLType type,
                                       std::initializer_list<ValueID> operands, uint32_t aux,
                                       Precision precision, std::string debugName) {
  return AddValueNode(kind, type, operands.begin(), operands.size(), aux, precision,
                      std::move(debugName));
}

uint32_t ProgramIRBuilder::AddEffectNode(IRNodeKind kind, const ValueID* operands, size_t count,
                                         uint32_t aux) {
  auto& stage = currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment;
  if (!CanAppend(stage.nodes.size())) {
    MarkFailed("the IR node table is full");
    return INVALID_NODE;
  }
  if (count > UINT8_MAX) {
    MarkFailed("a node carries more operands than one node can hold");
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

uint32_t ProgramIRBuilder::AddEffectNode(IRNodeKind kind, const std::vector<ValueID>& operands,
                                         uint32_t aux) {
  return AddEffectNode(kind, operands.data(), operands.size(), aux);
}

uint32_t ProgramIRBuilder::AddEffectNode(IRNodeKind kind, std::initializer_list<ValueID> operands,
                                         uint32_t aux) {
  return AddEffectNode(kind, operands.begin(), operands.size(), aux);
}

// ── Interface declarations ────────────────────────────────────────────────────────────────────

namespace {

ValueID AppendInterfaceValue(ProgramIR& ir, IRValueKind kind, SLType type, Precision precision,
                             ShaderStage stage) {
  IRValue value = {};
  value.type = type;
  value.precision = precision;
  value.kind = kind;
  value.stage = stage;
  const auto id = static_cast<ValueID>(ir.values.size());
  ir.values.push_back(value);
  return id;
}

}  // namespace

ValueID ProgramIRBuilder::AddAttribute(AttributeIR attribute) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  const auto known = attributesByName.find(attribute.name);
  if (known != attributesByName.end()) {
    if (ir.interface.attributes[known->second].type != attribute.type) {
      MarkFailed("attribute '" + attribute.name + "' is declared twice with different types");
      return INVALID_VALUE_ID;
    }
    return ir.interface.attributes[known->second].value;
  }
  // An attribute exists in the vertex stage's input interface whatever stage is emitting when the
  // declaration is recorded: the fragment stage has no attribute inputs to read it from.
  const auto id = AppendInterfaceValue(ir, IRValueKind::Attribute, attribute.type,
                                       attribute.precision, ShaderStage::Vertex);
  attribute.location = nextAttributeLocation++;
  attribute.value = id;
  ir.interface.attributes.push_back(std::move(attribute));
  attributesByName.emplace(ir.interface.attributes.back().name,
                           static_cast<ValueID>(ir.interface.attributes.size() - 1));
  return id;
}

ValueID ProgramIRBuilder::AddVarying(VaryingIR varying) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  const auto known = varyingsByName.find(varying.name);
  if (known != varyingsByName.end()) {
    if (ir.interface.varyings[known->second].type != varying.type) {
      MarkFailed("varying '" + varying.name + "' is declared twice with different types");
      return INVALID_VALUE_ID;
    }
    return ir.interface.varyings[known->second].value;
  }
  const auto id =
      AppendInterfaceValue(ir, IRValueKind::Varying, varying.type, varying.precision, currentStage);
  varying.location = nextVaryingLocation++;
  varying.value = id;
  ir.interface.varyings.push_back(std::move(varying));
  varyingsByName.emplace(ir.interface.varyings.back().name,
                         static_cast<ValueID>(ir.interface.varyings.size() - 1));
  return id;
}

UniformBlockIR& ProgramIRBuilder::EnsureUniformBlock(ShaderStage stage, uint32_t binding) {
  for (auto& block : ir.interface.uniformBlocks) {
    if (block.stage == stage) {
      return block;
    }
  }
  UniformBlockIR block = {};
  block.stage = stage;
  block.binding = binding;
  block.name = stage == ShaderStage::Vertex ? VertexUniformBlockName : FragmentUniformBlockName;
  ir.interface.uniformBlocks.push_back(block);
  return ir.interface.uniformBlocks.back();
}

ValueID ProgramIRBuilder::AddUniform(UniformIR uniform) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  const UniformIR* existing = nullptr;
  const auto known = uniformsByName.find(uniform.name);
  if (known != uniformsByName.end()) {
    existing = &ir.interface.uniforms[known->second];
  }
  if (existing != nullptr) {
    // One name is one value: declaring it in both stages would make the two members share the
    // storage of whichever stage came first, and the upload would write the wrong one.
    if (existing->stage != uniform.stage) {
      MarkFailed("the uniform '" + uniform.name + "' is declared in both stages");
      return INVALID_VALUE_ID;
    }
    // A repeat registration is free only when both sides describe the same member: a type or
    // count drift means two different values were registered under one name, and returning the
    // existing value would silently upload the wrong bytes.
    if (existing->type != uniform.type || existing->count != uniform.count) {
      MarkFailed("the uniform '" + uniform.name +
                 "' is registered twice with different types or counts");
      return INVALID_VALUE_ID;
    }
    return existing->value;
  }
  if (uniform.count == 0) {
    MarkFailed("the uniform '" + uniform.name + "' declares a zero element count");
    return INVALID_VALUE_ID;
  }
  const auto layout = Std140LayoutOf(uniform.type);
  if (layout.size == 0) {
    MarkFailed("the uniform '" + uniform.name + "' has a type that cannot be a block member");
    return INVALID_VALUE_ID;
  }
  if (uniform.baseName.empty()) {
    uniform.baseName = uniform.name;
  }
  uniform.binding =
      uniform.stage == ShaderStage::Vertex ? VERTEX_UBO_BINDING_POINT : FRAGMENT_UBO_BINDING_POINT;
  auto& cursor = uniform.stage == ShaderStage::Vertex ? vertexUniformCursor : fragmentUniformCursor;
  const auto limit = std::numeric_limits<uint32_t>::max();
  // std140 aligns an array's base to max(element alignment, 16), the same rule its 16-byte stride
  // follows. A scalar array declared after a four-byte member would otherwise land on offset 4
  // while the GLSL compiler places it on 16. Metal and WebGPU stride an element by its natural size
  // instead, so validation refuses a scalar array there: this decides the layout for the backends
  // that can express it.
  const auto elementAlignment = layout.alignment == 0 ? 1u : layout.alignment;
  const auto alignment = uniform.count > 1 ? std::max(elementAlignment, 16u) : elementAlignment;
  if (uniform.count > 1 && layout.arrayStride > limit / uniform.count) {
    MarkFailed("the uniform array '" + uniform.name + "' is larger than a block can hold");
    return INVALID_VALUE_ID;
  }
  if (cursor > limit - (alignment - 1)) {
    MarkFailed("the uniform block of one stage grows beyond four gigabytes");
    return INVALID_VALUE_ID;
  }
  uniform.offset = Std140AlignUp(cursor, alignment);
  uniform.arrayStride = layout.arrayStride;
  uniform.size = uniform.count > 1 ? layout.arrayStride * uniform.count : layout.size;
  if (uniform.size > limit - uniform.offset) {
    MarkFailed("the uniform '" + uniform.name + "' does not fit before the block wraps");
    return INVALID_VALUE_ID;
  }
  // The uniform's stage is the declaration's, not the emitter's: a program-level uniform such as
  // RTAdjust is declared before the vertex stage starts emitting, and its value must still read as
  // a vertex-stage resource.
  const auto id = AppendInterfaceValue(ir, IRValueKind::Uniform, uniform.type, uniform.precision,
                                       uniform.stage);
  cursor = uniform.offset + uniform.size;
  uniform.value = id;
  auto& block = EnsureUniformBlock(uniform.stage, uniform.binding);
  block.size = Std140AlignUp(cursor, 16);
  ir.interface.uniforms.push_back(std::move(uniform));
  uniformsByName.emplace(ir.interface.uniforms.back().name,
                         static_cast<ValueID>(ir.interface.uniforms.size() - 1));
  return id;
}

void ProgramIRBuilder::EnterProcessor(uint32_t ownerIndex, std::string suffix) {
  processorOwner = ownerIndex;
  processorSuffix = std::move(suffix);
}

ValueID ProgramIRBuilder::AddOpUniform(const std::string& baseName, SLType type, ShaderStage stage,
                                       uint32_t count) {
  UniformIR uniform = {};
  uniform.name = baseName + processorSuffix;
  uniform.type = type;
  uniform.stage = stage;
  uniform.count = count;
  uniform.precision = Precision::High;
  uniform.baseName = baseName;
  uniform.owner = processorOwner;
  return AddUniform(std::move(uniform));
}

ValueID ProgramIRBuilder::AddSampler(SamplerIR sampler) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  const auto known = samplersByName.find(sampler.name);
  if (known != samplersByName.end()) {
    const auto& existing = ir.interface.samplers[known->second];
    if (existing.type != sampler.type) {
      MarkFailed("sampler '" + sampler.name + "' is declared twice with different types");
      return INVALID_VALUE_ID;
    }
    return existing.value;
  }
  const auto id = AppendInterfaceValue(ir, IRValueKind::Sampler, sampler.type, Precision::Default,
                                       currentStage);
  sampler.binding = nextSamplerBinding++;
  sampler.value = id;
  ir.interface.samplers.push_back(std::move(sampler));
  samplersByName.emplace(ir.interface.samplers.back().name,
                         static_cast<ValueID>(ir.interface.samplers.size() - 1));
  return id;
}

ValueID ProgramIRBuilder::FindAttribute(const std::string& name) const {
  const auto found = attributesByName.find(name);
  return found == attributesByName.end() ? INVALID_VALUE_ID
                                         : ir.interface.attributes[found->second].value;
}

ValueID ProgramIRBuilder::FindUniform(const std::string& name) const {
  const auto found = uniformsByName.find(name);
  return found == uniformsByName.end() ? INVALID_VALUE_ID
                                       : ir.interface.uniforms[found->second].value;
}

const UniformIR* ProgramIRBuilder::FindUniformByValue(ValueID id) const {
  for (const auto& uniform : ir.interface.uniforms) {
    if (uniform.value == id) {
      return &uniform;
    }
  }
  return nullptr;
}

// ── Pure nodes ────────────────────────────────────────────────────────────────────────────────

ValueID ProgramIRBuilder::CreateConstant(float value, Precision precision) {
  // A literal spells the same wherever it prints, so one value serves every occurrence.
  const auto key = static_cast<uint64_t>(FloatBits(value)) |
                   (static_cast<uint64_t>(precision) << 40u) | (1ull << 44u) |
                   (currentStage == ShaderStage::Vertex ? 1ull << 48u : 0ull);
  const auto found = constants.find(key);
  if (found != constants.end()) {
    return found->second;
  }
  const auto id =
      AddValueNode(IRNodeKind::ConstFloat, SLType::Float, {}, FloatBits(value), precision, {});
  constants.emplace(key, id);
  return id;
}

ValueID ProgramIRBuilder::CreateIntConstant(int32_t value) {
  const auto key = static_cast<uint64_t>(static_cast<uint32_t>(value)) | (2ull << 44u) |
                   (currentStage == ShaderStage::Vertex ? 1ull << 48u : 0ull);
  const auto found = constants.find(key);
  if (found != constants.end()) {
    return found->second;
  }
  const auto id = AddValueNode(IRNodeKind::ConstInt, SLType::Int, {}, static_cast<uint32_t>(value),
                               Precision::High, {});
  constants.emplace(key, id);
  return id;
}

ValueID ProgramIRBuilder::CreateSwizzle(ValueID source, const SwizzleMask& mask,
                                        std::string debugName) {
  if (!CheckOperand(source, "swizzle")) {
    return INVALID_VALUE_ID;
  }
  // A scalar has one component, so selecting it adds no node and nothing to print.
  if (mask.count == 1 && SLTypeComponentCount(ir.values[source].type) == 1) {
    return source;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSwizzle(ir.values[source].type, mask, &type, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Swizzle, type, {source}, PackSwizzleMask(mask), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRBuilder::CreateSwizzle(ValueID source, std::string swizzle,
                                        std::string debugName) {
  SwizzleMask mask = {};
  if (!ParseSwizzleMask(swizzle, &mask)) {
    MarkFailed("a swizzle spelling must select one to four components");
    return INVALID_VALUE_ID;
  }
  return CreateSwizzle(source, mask, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateConstruct(SLType type, const std::vector<ValueID>& args) {
  std::vector<SLType> operandTypes = {};
  operandTypes.reserve(args.size());
  for (const auto argument : args) {
    if (!CheckOperand(argument, "construct operand")) {
      return INVALID_VALUE_ID;
    }
    operandTypes.push_back(ir.values[argument].type);
  }
  std::string error = {};
  if (!TypeCheckConstruct(type, operandTypes, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Construct, type, args, 0, Precision::High, {});
}

ValueID ProgramIRBuilder::CreateBinary(IRBinaryOp op, ValueID left, ValueID right,
                                       std::string debugName) {
  if (!CheckOperand(left, "binary left operand") || !CheckOperand(right, "binary right operand")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckBinary(op, ir.values[left].type, ir.values[right].type, &type, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Binary, type, {left, right}, static_cast<uint32_t>(op),
                      Precision::High, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateCall(OperatorID op, const std::vector<ValueID>& args,
                                     std::string debugName) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  const auto* desc = FindOperator(op);
  if (desc == nullptr) {
    MarkFailed("a call names an operator the manifest does not carry");
    return INVALID_VALUE_ID;
  }
  // A vertex-stage operator's body is printed into the vertex shell alone and a fragment-stage
  // operator's into the fragment shell alone, so a call from the other stage would name a function
  // the shader does not carry. The check runs both ways.
  const bool vertexOperator = desc->stage == OperatorStage::Vertex;
  const auto expectedStage = vertexOperator ? ShaderStage::Vertex : ShaderStage::Fragment;
  if (currentStage != expectedStage) {
    MarkFailed("the operator '" + std::string(desc->debugName) + "' belongs to the " +
               (vertexOperator ? "vertex" : "fragment") + " stage");
    return INVALID_VALUE_ID;
  }
  std::vector<SLType> argTypes = {};
  argTypes.reserve(args.size());
  for (const auto argument : args) {
    if (!CheckOperand(argument, "call argument")) {
      return INVALID_VALUE_ID;
    }
    argTypes.push_back(ir.values[argument].type);
  }
  std::string error = {};
  if (!TypeCheckCall(*desc, argTypes, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Call, desc->returnType, args, static_cast<uint32_t>(op),
                      Precision::High, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateBuiltin(IRBuiltin builtin) {
  if (builtin != IRBuiltin::FragCoord) {
    MarkFailed("a builtin read names a builtin the IR does not carry");
    return INVALID_VALUE_ID;
  }
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("a builtin read belongs to the fragment stage");
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Builtin, SLType::Float4, {}, static_cast<uint32_t>(builtin),
                      Precision::High, "gl_FragCoord");
}

ValueID ProgramIRBuilder::CreateTextureSample(ValueID sampler, ValueID coordinate,
                                              std::string debugName) {
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("an implicit-lod texture read belongs to the fragment stage");
    return INVALID_VALUE_ID;
  }
  if (!CheckOperand(sampler, "texture read sampler") ||
      !CheckOperand(coordinate, "texture read coordinate")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSample(ir.values[sampler].type, ir.values[coordinate].type, &type, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Sample, type, {sampler, coordinate},
                      static_cast<uint32_t>(ir.values[sampler].type), Precision::High,
                      std::move(debugName));
}

ValueID ProgramIRBuilder::Index(ValueID array, ValueID index) {
  if (!CheckOperand(array, "array element array") || !CheckOperand(index, "array element index")) {
    return INVALID_VALUE_ID;
  }
  const auto* uniform = FindUniformByValue(array);
  if (uniform == nullptr || uniform->count < 2) {
    MarkFailed("an array element reads a value that is not a uniform array");
    return INVALID_VALUE_ID;
  }
  if (ir.values[index].type != SLType::Int) {
    MarkFailed("an array index must be an int value");
    return INVALID_VALUE_ID;
  }
  // A compile-time index is checked here. A runtime one (a loop counter) cannot be, so the shader
  // reads whatever the loop bound allows.
  const auto* indexNode = ir.NodeOf(index);
  if (indexNode != nullptr && indexNode->kind == IRNodeKind::ConstInt) {
    if (indexNode->aux >= uniform->count) {
      MarkFailed("an array element index is outside the uniform array");
      return INVALID_VALUE_ID;
    }
  }
  return AddValueNode(IRNodeKind::Index, uniform->type, {array, index}, 0, Precision::High, {});
}

ValueID ProgramIRBuilder::CreateConvert(ValueID source, SLType target) {
  if (!CheckOperand(source, "conversion source")) {
    return INVALID_VALUE_ID;
  }
  if (ir.values[source].type == target) {
    return source;
  }
  std::string error = {};
  if (!TypeCheckConvert(ir.values[source].type, target, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::Convert, target, {source}, 0, Precision::High, {});
}

ValueID ProgramIRBuilder::ReadDestinationColor() {
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("the framebuffer color belongs to the fragment stage");
    return INVALID_VALUE_ID;
  }
  return AddValueNode(IRNodeKind::ReadDestinationColor, SLType::Float4, {}, 0, Precision::High,
                      "tgfx_FragColor");
}

// ── Slots ─────────────────────────────────────────────────────────────────────────────────────

ProgramIRBuilder::SlotID ProgramIRBuilder::CreateSlot(SLType type, std::string debugName) {
  if (Failed()) {
    return 0;
  }
  if (IsSamplerType(type) || type == SLType::Void) {
    MarkFailed(std::string("a slot cannot hold ") + SLTypeName(type));
    return 0;
  }
  Slot slot = {};
  slot.type = type;
  const auto width = SLTypeComponentCount(type);
  slot.width = width == 0 ? 1 : static_cast<uint8_t>(width);
  slot.debugName = std::move(debugName);
  const auto& list = currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment;
  slot.createdAt = static_cast<uint32_t>(list.nodes.size());
  slots.push_back(std::move(slot));
  // Every open region sized its bookkeeping when it opened, so a slot born inside one needs an
  // entry there: it had no state, no value on the path that skipped the body, and nothing written
  // yet. The region ends skip it by the node count it was created at.
  for (auto& open : openIfs) {
    open.saved.push_back({});
    open.savedValues.push_back(INVALID_VALUE_ID);
    open.dirty.push_back(0);
  }
  for (auto& open : openLoops) {
    open.saved.push_back({});
    open.dirty.push_back(0);
  }
  return static_cast<SlotID>(slots.size() - 1);
}

ValueID ProgramIRBuilder::ValueOf(const SlotState& state, SLType type, uint8_t width) {
  bool same = true;
  for (uint8_t component = 1; component < width; ++component) {
    same = same && state.components[component] == state.components[0];
  }
  if (same) {
    return state.components[0];
  }
  std::vector<ValueID> operands(state.components, state.components + width);
  return CreateConstruct(type, operands);
}

ValueID ProgramIRBuilder::ReadSlot(SlotID slot) {
  if (Failed() || slot >= slots.size()) {
    MarkFailed("a read names a slot the program does not carry");
    return INVALID_VALUE_ID;
  }
  const auto& entry = slots[slot];
  const uint8_t required = static_cast<uint8_t>((1u << entry.width) - 1u);
  if ((entry.state.assignedMask & required) != required) {
    std::string missing = {};
    for (uint8_t component = 0; component < entry.width; ++component) {
      if ((entry.state.assignedMask & (1u << component)) == 0) {
        missing += "xyzw"[component];
      }
    }
    MarkFailed(SlotLabel(entry.debugName, slot) + std::string(" is read before its component ") +
               missing + " is assigned");
    return INVALID_VALUE_ID;
  }
  return ValueOf(entry.state, entry.type, entry.width);
}

void ProgramIRBuilder::AssignSlot(SlotID slot, ValueID value) {
  if (Failed() || slot >= slots.size()) {
    MarkFailed("an assignment names a slot the program does not carry");
    return;
  }
  auto& entry = slots[slot];
  if (!CheckType(value, entry.type, "assignment source")) {
    return;
  }
  for (uint8_t component = 0; component < entry.width; ++component) {
    entry.state.components[component] = value;
  }
  entry.state.assignedMask = static_cast<uint8_t>((1u << entry.width) - 1u);
  for (auto& open : openIfs) {
    open.dirty[slot] = 1;
  }
  for (auto& open : openLoops) {
    open.dirty[slot] = 1;
  }
}

void ProgramIRBuilder::AssignSlotComponent(SlotID slot, const SwizzleMask& mask, ValueID value) {
  if (Failed() || slot >= slots.size()) {
    MarkFailed("an assignment names a slot the program does not carry");
    return;
  }
  auto& entry = slots[slot];
  if (mask.count == 0 || mask.count > 4) {
    MarkFailed("a component assignment selects one to four components");
    return;
  }
  for (size_t index = 0; index < mask.count; ++index) {
    if (mask.components[index] >= entry.width) {
      MarkFailed(SlotLabel(entry.debugName, slot) + " has no component the assignment selects");
      return;
    }
    for (size_t other = index + 1; other < mask.count; ++other) {
      if (mask.components[index] == mask.components[other]) {
        MarkFailed("an assignment writes one component twice");
        return;
      }
    }
  }
  const auto componentType = VectorTypeOf(FamilyOf(entry.type), mask.count);
  if (!CheckType(value, componentType, "component assignment source")) {
    return;
  }
  if (mask.count == 1) {
    entry.state.components[mask.components[0]] = value;
    entry.state.assignedMask |= static_cast<uint8_t>(1u << mask.components[0]);
  } else {
    // Several components take one value: the source carries exactly the selected width, so each
    // selected component reads its own part through a selection of the source.
    for (size_t index = 0; index < mask.count; ++index) {
      const auto component = mask.components[index];
      SwizzleMask pick = {};
      pick.count = 1;
      pick.components[0] = static_cast<uint8_t>(index);
      entry.state.components[component] = CreateSwizzle(value, pick);
      entry.state.assignedMask |= static_cast<uint8_t>(1u << component);
    }
  }
  for (auto& open : openIfs) {
    open.dirty[slot] = 1;
  }
  for (auto& open : openLoops) {
    open.dirty[slot] = 1;
  }
}

// ── Effects ───────────────────────────────────────────────────────────────────────────────────

void ProgramIRBuilder::StoreColorOutput(ValueID src) {
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("the color output is written from the vertex stage");
    return;
  }
  if (!CheckType(src, SLType::Float4, "color output source")) {
    return;
  }
  if (!outputSwizzle.empty()) {
    src = CreateSwizzle(src, outputSwizzle);
    if (src == INVALID_VALUE_ID) {
      return;
    }
  }
  AddEffectNode(IRNodeKind::StoreColorOutput, {src}, 0);
}

void ProgramIRBuilder::StorePosition(ValueID src) {
  if (currentStage != ShaderStage::Vertex) {
    MarkFailed("the clip-space position is written from the fragment stage");
    return;
  }
  if (!CheckType(src, SLType::Float4, "clip-space position source")) {
    return;
  }
  AddEffectNode(IRNodeKind::StorePosition, {src}, 0);
}

void ProgramIRBuilder::StoreVarying(ValueID varying, ValueID src) {
  if (currentStage != ShaderStage::Vertex) {
    MarkFailed("a varying is only written from the vertex stage");
    return;
  }
  if (!CheckOperand(varying, "varying store") || !CheckOperand(src, "varying source")) {
    return;
  }
  if (ir.values[varying].kind != IRValueKind::Varying) {
    MarkFailed("a varying store targets a value that is not a varying");
    return;
  }
  if (ir.values[varying].type != ir.values[src].type) {
    MarkFailed("a varying store writes a value of another type");
    return;
  }
  ir.values[varying].flags |= VaryingStored;
  AddEffectNode(IRNodeKind::StoreVarying, {varying, src}, 0);
}

void ProgramIRBuilder::CreateDiscard(ValueID condition) {
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("a discard belongs to the fragment stage");
    return;
  }
  if (!CheckOperand(condition, "discard condition")) {
    return;
  }
  const auto type = ir.values[condition].type;
  if (type != SLType::Float3 && type != SLType::Float4) {
    MarkFailed("a discard condition must be a three or four component float value");
    return;
  }
  AddEffectNode(IRNodeKind::Discard, {condition}, 0);
}

void ProgramIRBuilder::CreateDiscardWhen(ValueID condition) {
  CreateDiscardWhen(IRConditionOp::GreaterThanZero, condition, INVALID_VALUE_ID);
}

void ProgramIRBuilder::CreateDiscardWhen(IRConditionOp op, ValueID left, ValueID right) {
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("a conditional discard belongs to the fragment stage");
    return;
  }
  if (!CheckConditionTest(op, left, right, "conditional discard test")) {
    return;
  }
  std::vector<ValueID> operands = {left};
  if (op != IRConditionOp::GreaterThanZero) {
    operands.push_back(right);
  }
  AddEffectNode(IRNodeKind::DiscardWhen, operands, static_cast<uint32_t>(op));
}

void ProgramIRBuilder::CreateBreakWhen(ValueID condition) {
  CreateBreakWhen(IRConditionOp::GreaterThanZero, condition, INVALID_VALUE_ID);
}

void ProgramIRBuilder::CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right) {
  if (openLoops.empty()) {
    MarkFailed("a break has no open loop to leave");
    return;
  }
  if (!CheckConditionTest(op, left, right, "conditional break test")) {
    return;
  }
  std::vector<ValueID> operands = {left};
  if (op != IRConditionOp::GreaterThanZero) {
    operands.push_back(right);
  }
  // The break leaves the loop with what each carried slot holds at this point, so the node records
  // one exit value per loop argument.
  auto& loop = openLoops.back();
  for (const auto slot : loop.argSlots) {
    operands.push_back(ValueOf(slots[slot].state, slots[slot].type, slots[slot].width));
  }
  const auto node = AddEffectNode(IRNodeKind::BreakWhen, operands, static_cast<uint32_t>(op));
  if (node != INVALID_NODE) {
    loop.breakNodes.push_back(node);
  }
}

// ── Control ───────────────────────────────────────────────────────────────────────────────────

bool ProgramIRBuilder::CheckLoopStep(ValueID step, std::string* error) const {
  if (step == INVALID_VALUE_ID || step >= ir.values.size()) {
    *error = "a loop step must be a positive int constant so termination can be proven";
    return false;
  }
  const auto* node = ir.NodeOf(step);
  if (node == nullptr || node->kind != IRNodeKind::ConstInt) {
    *error = "a loop step must be a positive int constant so termination can be proven";
    return false;
  }
  // Zero never advances and a negative step only decreases the counter under a <= test, so both
  // run forever once the body is entered.
  if (node->aux == 0 || (node->aux & 0x80000000u) != 0) {
    *error = "a loop step must be a positive int constant";
    return false;
  }
  return true;
}

ValueID ProgramIRBuilder::BeginForLoop(ValueID init, ValueID bound, ValueID step,
                                       const std::string& counterName) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  if (!CheckOperand(init, "loop initial value") || !CheckOperand(bound, "loop bound") ||
      !CheckOperand(step, "loop step")) {
    return INVALID_VALUE_ID;
  }
  std::string error = {};
  if (!TypeCheckLoopHeader(ir.values[init].type, ir.values[bound].type, ir.values[step].type,
                           &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  std::string stepError = {};
  if (!CheckLoopStep(step, &stepError)) {
    MarkFailed(std::move(stepError));
    return INVALID_VALUE_ID;
  }

  OpenLoop loop = {};
  loop.saved.reserve(slots.size());
  for (const auto& slot : slots) {
    loop.saved.push_back(slot.state);
    loop.dirty.push_back(0);
    const uint8_t required = static_cast<uint8_t>((1u << slot.width) - 1u);
    if ((slot.state.assignedMask & required) == required) {
      loop.argSlots.push_back(static_cast<SlotID>(loop.saved.size() - 1));
    }
  }
  if (loop.argSlots.size() > MAX_LOOP_ARGUMENTS) {
    MarkFailed("a loop carries more slots than one program may");
    return INVALID_VALUE_ID;
  }

  std::vector<ValueID> headerOperands = {init, bound, step};
  const auto beginNode = AddEffectNode(IRNodeKind::ForBegin, {}, 0);
  if (beginNode == INVALID_NODE) {
    return INVALID_VALUE_ID;
  }
  loop.beginNode = beginNode;
  openRegions.push_back(beginNode);

  const auto counter =
      AddValueNode(IRNodeKind::LoopCounter, SLType::Int, {}, 0, Precision::High, counterName);
  if (counter == INVALID_VALUE_ID) {
    openRegions.pop_back();
    return INVALID_VALUE_ID;
  }
  // The counter lowers to a variable of its own, so it takes a temp number no argument shares.
  (currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment)
      .nodes[ir.values[counter].node]
      .temp = nextTemp++;

  // Every slot that had a definition when the loop opened becomes a loop argument, so a read
  // inside the body sees the value of the previous iteration without the builder knowing yet
  // whether the body writes it. The header's operand list is filled in once the arguments exist.
  auto& list = currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment;
  for (const auto slot : loop.argSlots) {
    auto& entry = slots[slot];
    const auto initial = ValueOf(entry.state, entry.type, entry.width);
    if (initial == INVALID_VALUE_ID) {
      openRegions.pop_back();
      return INVALID_VALUE_ID;
    }
    const auto arg = AddValueNode(IRNodeKind::LoopArg, entry.type, {initial}, 0, Precision::High,
                                  entry.debugName);
    if (arg == INVALID_VALUE_ID) {
      openRegions.pop_back();
      return INVALID_VALUE_ID;
    }
    list.nodes[ir.values[arg].node].temp = nextTemp++;
    for (uint8_t component = 0; component < entry.width; ++component) {
      entry.state.components[component] = arg;
    }
    loop.argInitials.push_back(initial);
    loop.argTemps.push_back(list.nodes[ir.values[arg].node].temp);
    headerOperands.push_back(arg);
  }
  auto& begin = list.nodes[beginNode];
  begin.operandOffset = AppendOperands(headerOperands);
  begin.operandCount = static_cast<uint8_t>(headerOperands.size());
  // The bounds join the node after its facts were recorded, and the text spells each of them in
  // the loop header.
  for (size_t k = 0; k < LOOP_HEADER_FIXED_OPERANDS; ++k) {
    ++ir.values[headerOperands[k]].uses;
  }
  openLoops.push_back(std::move(loop));
  return counter;
}

void ProgramIRBuilder::EndForLoop() {
  if (Failed() || openLoops.empty()) {
    if (!Failed()) {
      MarkFailed("a for loop end has no matching begin");
    }
    return;
  }
  auto loop = std::move(openLoops.back());
  openLoops.pop_back();
  openRegions.pop_back();

  std::vector<ValueID> yields = {};
  uint32_t changedMask = 0;
  std::vector<std::pair<size_t, ValueID>> results = {};
  for (size_t index = 0; index < loop.argSlots.size(); ++index) {
    const auto slot = loop.argSlots[index];
    auto& entry = slots[slot];
    const uint8_t required = static_cast<uint8_t>((1u << entry.width) - 1u);
    if (loop.dirty[slot] == 0) {
      yields.push_back(loop.argInitials[index]);
      continue;
    }
    if ((entry.state.assignedMask & required) != required) {
      MarkFailed(
          SlotLabel(entry.debugName, slot) +
          " is only partly assigned inside the loop and has no value when it runs zero times");
      return;
    }
    const auto yield = ValueOf(entry.state, entry.type, entry.width);
    if (yield == INVALID_VALUE_ID) {
      return;
    }
    yields.push_back(yield);
    changedMask |= 1u << index;
    results.emplace_back(index, yield);
  }
  // A slot with no definition when the loop opened and one written inside it has no value when the
  // loop runs zero times. A slot created inside the body is different: it never existed outside
  // the loop, so it needs no value there.
  for (size_t slot = 0; slot < slots.size(); ++slot) {
    if (loop.dirty[slot] == 0 || slots[slot].createdAt > loop.beginNode ||
        std::find(loop.argSlots.begin(), loop.argSlots.end(), static_cast<SlotID>(slot)) !=
            loop.argSlots.end()) {
      continue;
    }
    MarkFailed(SlotLabel(slots[slot].debugName, static_cast<SlotID>(slot)) +
               " is first assigned inside the loop and has no value when it runs zero times");
    return;
  }

  const auto endNode = AddEffectNode(IRNodeKind::ForEnd, yields, changedMask);
  if (endNode != INVALID_NODE) {
    (currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment).nodes[loop.beginNode].link =
        endNode;
  }
  if (Failed()) {
    return;
  }

  // The loop's result for a changed argument is what the slot holds on every path out: the value
  // it entered with when the loop ran zero times, the last yield when it ran out, and what each
  // break left behind.
  auto& list = currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment;
  for (const auto& [index, yield] : results) {
    const auto slot = loop.argSlots[index];
    auto& entry = slots[slot];
    std::vector<ValueID> operands = {loop.argInitials[index], yield};
    for (const auto breakNode : loop.breakNodes) {
      const auto& node = list.nodes[breakNode];
      // A break's operands are its test, then one exit value per loop argument.
      const size_t testCount = ConditionOperandCount(node);
      operands.push_back(OperandsOf(list, node)[testCount + index]);
    }
    const auto result =
        AddValueNode(IRNodeKind::LoopResult, entry.type, operands, static_cast<uint32_t>(index),
                     Precision::High, entry.debugName);
    if (result == INVALID_VALUE_ID) {
      return;
    }
    list.nodes[ir.values[result].node].temp = loop.argTemps[index];
    for (uint8_t component = 0; component < entry.width; ++component) {
      entry.state.components[component] = result;
    }
  }
  // An argument the body never changed reads as the value it entered with, and a slot the body
  // never touched keeps its state.
  for (size_t slot = 0; slot < slots.size(); ++slot) {
    if (loop.dirty[slot] != 0) {
      continue;
    }
    slots[slot].state = loop.saved[slot];
  }
}

bool ProgramIRBuilder::BeginIf(IRConditionOp op, ValueID left, ValueID right) {
  if (Failed()) {
    return false;
  }
  if (!CheckConditionTest(op, left, right, "branch test")) {
    return false;
  }
  OpenIf branch = {};
  branch.saved.reserve(slots.size());
  branch.savedValues.reserve(slots.size());
  for (const auto& slot : slots) {
    branch.saved.push_back(slot.state);
    const uint8_t required = static_cast<uint8_t>((1u << slot.width) - 1u);
    branch.savedValues.push_back((slot.state.assignedMask & required) == required
                                     ? ValueOf(slot.state, slot.type, slot.width)
                                     : INVALID_VALUE_ID);
    branch.dirty.push_back(0);
  }
  if (Failed()) {
    return false;
  }
  std::vector<ValueID> operands = {left};
  if (op != IRConditionOp::GreaterThanZero) {
    operands.push_back(right);
  }
  const auto beginNode = AddEffectNode(IRNodeKind::IfBegin, operands, static_cast<uint32_t>(op));
  if (beginNode == INVALID_NODE) {
    return false;
  }
  branch.beginNode = beginNode;
  openRegions.push_back(beginNode);
  openIfs.push_back(std::move(branch));
  return true;
}

void ProgramIRBuilder::EndIf() {
  if (Failed() || openIfs.empty()) {
    if (!Failed()) {
      MarkFailed("a branch end has no matching begin");
    }
    return;
  }
  auto branch = std::move(openIfs.back());
  openIfs.pop_back();
  openRegions.pop_back();

  std::vector<ValueID> elseValues = {};
  std::vector<ValueID> thenValues = {};
  std::vector<size_t> mergedSlots = {};
  for (size_t slot = 0; slot < slots.size(); ++slot) {
    if (branch.dirty[slot] == 0) {
      continue;
    }
    auto& entry = slots[slot];
    if (entry.createdAt > branch.beginNode) {
      // The slot was created inside the branch: it lives and dies with it, so it needs no value
      // on the path that skips the branch.
      continue;
    }
    const uint8_t required = static_cast<uint8_t>((1u << entry.width) - 1u);
    if (branch.savedValues[slot] == INVALID_VALUE_ID) {
      MarkFailed(
          SlotLabel(entry.debugName, static_cast<SlotID>(slot)) +
          " is first assigned inside the branch and has no value when the branch is skipped");
      return;
    }
    if ((entry.state.assignedMask & required) != required) {
      MarkFailed(SlotLabel(entry.debugName, static_cast<SlotID>(slot)) +
                 " is only partly assigned inside the branch and has no value when the branch is "
                 "skipped");
      return;
    }
    const auto thenValue = ValueOf(entry.state, entry.type, entry.width);
    if (thenValue == INVALID_VALUE_ID) {
      return;
    }
    elseValues.push_back(branch.savedValues[slot]);
    thenValues.push_back(thenValue);
    mergedSlots.push_back(slot);
  }
  if (Failed()) {
    return;
  }

  // The end node carries what the branch left in each changed slot, and the merges that follow it
  // carry both sides. The begin node learns its merges here, so a printer can declare each merge's
  // variable ahead of the branch.
  const auto endNode = AddEffectNode(IRNodeKind::IfEnd, thenValues, 0);
  if (endNode != INVALID_NODE) {
    (currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment).nodes[branch.beginNode].link =
        endNode;
  }
  if (Failed()) {
    return;
  }
  auto& list = currentStage == ShaderStage::Vertex ? ir.vertex : ir.fragment;
  auto& begin = list.nodes[branch.beginNode];
  const auto existing = OperandsOf(list, begin);
  std::vector<ValueID> all(existing.begin(), existing.end());
  all.insert(all.end(), elseValues.begin(), elseValues.end());
  if (all.size() > UINT8_MAX) {
    MarkFailed("a branch carries more values than one node can hold");
    return;
  }
  begin.operandOffset = AppendOperands(all);
  begin.operandCount = static_cast<uint8_t>(all.size());
  // The values the path that skips the branch carries join the node after its facts were recorded,
  // and the text spells each of them when it declares its merge's variable.
  for (const auto elseValue : elseValues) {
    ++ir.values[elseValue].uses;
  }

  for (size_t index = 0; index < mergedSlots.size(); ++index) {
    const auto slot = mergedSlots[index];
    auto& entry = slots[slot];
    const auto merge =
        AddValueNode(IRNodeKind::IfMerge, entry.type, {elseValues[index], thenValues[index]}, 0,
                     Precision::High, entry.debugName);
    if (merge == INVALID_VALUE_ID) {
      return;
    }
    list.nodes[ir.values[merge].node].temp = nextTemp++;
    for (uint8_t component = 0; component < entry.width; ++component) {
      entry.state.components[component] = merge;
    }
  }
}

ProgramIRBuilder::ForScope::ForScope(ProgramIRBuilder* builder, ValueID init, ValueID bound,
                                     ValueID step, const std::string& counterName)
    : builder(builder) {
  counterValue = builder->BeginForLoop(init, bound, step, counterName);
}

ProgramIRBuilder::ForScope::~ForScope() {
  if (counterValue != INVALID_VALUE_ID) {
    builder->EndForLoop();
  }
}

ProgramIRBuilder::IfScope::IfScope(ProgramIRBuilder* builder, IRConditionOp op, ValueID left,
                                   ValueID right)
    : builder(builder) {
  isOpen = builder != nullptr && builder->BeginIf(op, left, right);
}

ProgramIRBuilder::IfScope::~IfScope() {
  if (isOpen) {
    builder->EndIf();
  }
}

void ProgramIRBuilder::SetStage(ShaderStage stage) {
  // A region belongs to one stage's list, so a switch inside it would leave its begin and its end
  // in different lists. Refusing it here keeps every region paired at all times.
  if (!openRegions.empty()) {
    MarkFailed("the stage cannot change inside a loop or a branch");
    return;
  }
  if (Failed()) {
    return;
  }
  currentStage = stage;
}

void ProgramIRBuilder::SetOutputSwizzle(std::string swizzle) {
  outputSwizzle = std::move(swizzle);
}

}  // namespace tgfx
