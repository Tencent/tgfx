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

#include "gpu/ir/ProgramIRBuilder.h"
#include <algorithm>
#include <limits>
#include "gpu/ShaderBindingContract.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/IRTypeRules.h"

namespace tgfx {
namespace {

bool CanAppend(size_t count) {
  return count < static_cast<size_t>(INVALID_VALUE_ID);
}

// The stage outputs and the framebuffer-fetched destination color are written by the emitter that
// owns their stage, so an assignment through one of them would bypass the stage contract.
bool IsReadOnlyRole(IRStageRole role) {
  return role == IRStageRole::VertexPosition || role == IRStageRole::DestinationColor ||
         role == IRStageRole::FragmentOutput;
}

}  // namespace

void ProgramIRBuilder::ReportMissing(const char* what) {
  MarkFailed(std::string("the IR emitter is missing its ") + what);
}

uint32_t ProgramIRBuilder::CurrentScope() const {
  return openBlocks.empty() ? NO_SCOPE : openBlocks.back().index;
}

bool ProgramIRBuilder::CheckVisible(ValueID id, const char* what) {
  if (id == INVALID_VALUE_ID || id >= ir.values.size()) {
    MarkFailed(std::string("the ") + what + " was asked for an unknown value");
    return false;
  }
  const auto& value = ir.values[id];
  // A local or an expression belongs to exactly one stage, and an attribute or a uniform exists in
  // the interface of the stage that declared it: reading any of them from the other stage would
  // name something the shader does not carry. A varying, a sampler and a constant serve both.
  const bool stageBound = !HasNoStorage(value) || value.kind == IRValueKind::Attribute ||
                          value.kind == IRValueKind::Uniform;
  if (stageBound && value.stage != currentStage) {
    MarkFailed(std::string("the ") + what + " reads the value '" + value.debugName +
               "' outside the stage that declared it");
    return false;
  }
  if (HasNoStorage(value) || value.scope == NO_SCOPE) {
    return true;
  }
  for (const auto& open : openBlocks) {
    if (open.index == value.scope) {
      return true;
    }
  }
  MarkFailed(std::string("the ") + what + " reads the value '" + value.debugName +
             "' outside the block that owns it");
  return false;
}

bool ProgramIRBuilder::CheckConditionTest(IRConditionOp op, ValueID left, ValueID right,
                                          const char* what) {
  if (!CheckVisible(left, what)) {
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
  if (!CheckVisible(right, what)) {
    return false;
  }
  std::string error = {};
  if (!TypeCheckBranchTest(ir.values[left].type, ir.values[right].type, &error)) {
    MarkFailed(std::move(error));
    return false;
  }
  return true;
}

ValueID ProgramIRBuilder::CreateValue(SLType type, Precision precision, IRValueKind kind,
                                      std::string debugName) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  if (!CanAppend(ir.values.size())) {
    MarkFailed("the IR value table is full");
    return INVALID_VALUE_ID;
  }
  // An expression carries a name for the dump only: it expands in place, nothing resolves it by
  // name, and the body planner names its locals independently of it. A storage-backed value's name
  // is the key InternValue resolves by, and two of them sharing a name is a legal local
  // declaration the body planner renames apart.
  const bool namedStorage = !debugName.empty() && kind != IRValueKind::Expr;
  IRValue value = {};
  value.id = static_cast<ValueID>(ir.values.size());
  value.type = type;
  value.precision = precision;
  value.kind = kind;
  value.stage = currentStage;
  value.debugName = debugName;
  value.scope = CurrentScope();
  const auto id = value.id;
  ir.values.push_back(std::move(value));
  if (namedStorage) {
    valuesByName.emplace(debugName, id);
  }
  return id;
}

ValueID ProgramIRBuilder::InternValue(const std::string& name, SLType type, Precision precision,
                                      IRValueKind kind) {
  if (name.empty()) {
    return CreateValue(type, precision, kind);
  }
  const auto found = valuesByName.find(name);
  if (found != valuesByName.end()) {
    auto& value = ir.values[found->second];
    if (value.kind != kind) {
      MarkFailed("the name '" + name + "' already belongs to another kind of value");
      return INVALID_VALUE_ID;
    }
    if (!HasNoStorage(value) && value.stage != currentStage) {
      MarkFailed("the name '" + name + "' already belongs to a value the other stage created");
      return INVALID_VALUE_ID;
    }
    if (value.type == SLType::Void && type != SLType::Void) {
      value.type = type;
    } else if (type != SLType::Void && value.type != type) {
      MarkFailed("the name '" + name + "' is registered twice with different types");
      return INVALID_VALUE_ID;
    }
    return found->second;
  }
  return CreateValue(type, precision, kind, name);
}

ValueID ProgramIRBuilder::AddAttribute(AttributeIR attribute) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  for (const auto& existing : ir.interface.attributes) {
    if (existing.name == attribute.name) {
      if (existing.type != attribute.type) {
        MarkFailed("attribute '" + attribute.name + "' is declared twice with different types");
        return INVALID_VALUE_ID;
      }
      return InternValue(existing.name, existing.type, existing.precision, IRValueKind::Attribute);
    }
  }
  const auto precision = attribute.precision;
  const auto id = InternValue(attribute.name, attribute.type, precision, IRValueKind::Attribute);
  if (id == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  attribute.location = nextAttributeLocation++;
  attribute.value = id;
  // An attribute exists in the vertex stage's input interface whatever stage is emitting when the
  // declaration is recorded: the fragment stage has no attribute inputs to read it from.
  ir.values[id].stage = ShaderStage::Vertex;
  ir.interface.attributes.push_back(std::move(attribute));
  return id;
}

ValueID ProgramIRBuilder::AddVarying(VaryingIR varying) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  for (const auto& existing : ir.interface.varyings) {
    if (existing.name == varying.name) {
      if (existing.type != varying.type) {
        MarkFailed("varying '" + varying.name + "' is declared twice with different types");
        return INVALID_VALUE_ID;
      }
      return InternValue(existing.name, existing.type, existing.precision, IRValueKind::Varying);
    }
  }
  const auto precision = varying.precision;
  const auto id = InternValue(varying.name, varying.type, precision, IRValueKind::Varying);
  if (id == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  varying.location = nextVaryingLocation++;
  varying.value = id;
  ir.interface.varyings.push_back(std::move(varying));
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
  for (const auto& existing : ir.interface.uniforms) {
    if (existing.name != uniform.name) {
      continue;
    }
    // One name is one value: declaring it in both stages would make the two members share the
    // storage of whichever stage came first, and the upload would write the wrong one.
    if (existing.stage != uniform.stage) {
      MarkFailed("the uniform '" + uniform.name + "' is declared in both stages");
      return INVALID_VALUE_ID;
    }
    // A repeat registration is free only when both sides describe the same member: a type or
    // count drift means two different values were registered under one name, and returning the
    // existing value would silently upload the wrong bytes.
    if (existing.type != uniform.type || existing.count != uniform.count) {
      MarkFailed("the uniform '" + uniform.name +
                 "' is registered twice with different types or counts");
      return INVALID_VALUE_ID;
    }
    return InternValue(existing.name, existing.type, existing.precision, IRValueKind::Uniform);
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
  // while the GLSL compiler places it on 16.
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
  const auto id = InternValue(uniform.name, uniform.type, uniform.precision, IRValueKind::Uniform);
  if (id == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  cursor = uniform.offset + uniform.size;
  uniform.value = id;
  // The uniform's stage is the declaration's, not the emitter's: a program-level uniform such as
  // RTAdjust is declared before the vertex stage starts emitting, and its value must still read as
  // a vertex-stage resource.
  ir.values[id].stage = uniform.stage;
  auto& block = EnsureUniformBlock(uniform.stage, uniform.binding);
  block.size = Std140AlignUp(cursor, 16);
  ir.interface.uniforms.push_back(std::move(uniform));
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
  for (const auto& existing : ir.interface.samplers) {
    if (existing.name == sampler.name) {
      if (existing.type != sampler.type) {
        MarkFailed("sampler '" + sampler.name + "' is declared twice with different types");
        return INVALID_VALUE_ID;
      }
      return InternValue(existing.name, existing.type, Precision::Default, IRValueKind::Sampler);
    }
  }
  const auto id = InternValue(sampler.name, sampler.type, Precision::Default, IRValueKind::Sampler);
  if (id == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  sampler.binding = nextSamplerBinding++;
  sampler.value = id;
  ir.interface.samplers.push_back(std::move(sampler));
  return id;
}

ValueID ProgramIRBuilder::AddExpr(IRExpr expr, const std::string& debugName) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  if (!CanAppend(ir.exprs.size())) {
    MarkFailed("the IR expression table is full");
    return INVALID_VALUE_ID;
  }
  const auto result = CreateValue(expr.type, Precision::High, IRValueKind::Expr, debugName);
  if (result == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  expr.id = static_cast<ExprID>(ir.exprs.size());
  ir.values[result].definingExpr = expr.id;
  ir.exprs.push_back(std::move(expr));
  return result;
}

ValueID ProgramIRBuilder::Anchor(ValueID expression, const std::string& name) {
  if (Failed() || expression == INVALID_VALUE_ID) {
    return expression;
  }
  const auto& source = ir.values[expression];
  const auto anchored = CreateValue(source.type, source.precision, IRValueKind::Local, name);
  if (anchored == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  Assign({anchored}, expression);
  return Failed() ? INVALID_VALUE_ID : anchored;
}

ValueID ProgramIRBuilder::CreateConstant(float value, Precision precision) {
  const auto result = AddExpr(IRExpr(SLType::Float, FloatConstantData{FloatBits(value)}));
  if (result != INVALID_VALUE_ID) {
    ir.values[result].kind = IRValueKind::Constant;
    ir.values[result].precision = precision;
  }
  return result;
}

ValueID ProgramIRBuilder::CreateIntConstant(int32_t value) {
  const auto result = AddExpr(IRExpr(SLType::Int, IntConstantData{static_cast<uint32_t>(value)}));
  if (result != INVALID_VALUE_ID) {
    ir.values[result].kind = IRValueKind::Constant;
    ir.values[result].precision = Precision::High;
  }
  return result;
}

ValueID ProgramIRBuilder::CreateSwizzle(ValueID source, const SwizzleMask& mask,
                                        std::string debugName) {
  if (!CheckVisible(source, "swizzle")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSwizzle(ir.values[source].type, mask, &type, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddExpr(IRExpr(type, SwizzleData{source, mask}), debugName);
}

ValueID ProgramIRBuilder::CreateSwizzle(ValueID source, std::string swizzle,
                                        std::string debugName) {
  if (!CheckVisible(source, "swizzle")) {
    return INVALID_VALUE_ID;
  }
  SwizzleMask mask = {};
  if (!ParseSwizzleMask(swizzle, &mask)) {
    MarkFailed("a swizzle spelling must select one to four components");
    return INVALID_VALUE_ID;
  }
  return CreateSwizzle(source, mask, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateConstruct(SLType type, const std::vector<ValueID>& args) {
  std::vector<SLType> operandTypes = {};
  for (const auto argument : args) {
    if (!CheckVisible(argument, "construct operand")) {
      return INVALID_VALUE_ID;
    }
    operandTypes.push_back(ir.values[argument].type);
  }
  std::string error = {};
  if (!TypeCheckConstruct(type, operandTypes, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  // The slice is spelled into the pool after the expression exists, so an AddExpr failure leaves
  // no orphaned operands behind.
  const auto poolOffset = ir.operandPool.size();
  const auto result = AddExpr(IRExpr(type, ConstructData{static_cast<uint32_t>(poolOffset),
                                                         static_cast<uint8_t>(args.size())}),
                              std::string());
  if (result == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  ir.operandPool.insert(ir.operandPool.end(), args.begin(), args.end());
  return result;
}

ValueID ProgramIRBuilder::CreateBinary(IRBinaryOp op, ValueID left, ValueID right,
                                       std::string debugName) {
  if (!CheckVisible(left, "binary left operand") || !CheckVisible(right, "binary right operand")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckBinary(op, ir.values[left].type, ir.values[right].type, &type, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  return AddExpr(IRExpr(type, BinaryData{op, {left, right}}), debugName);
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
  for (const auto argument : args) {
    if (!CheckVisible(argument, "call argument")) {
      return INVALID_VALUE_ID;
    }
    argTypes.push_back(ir.values[argument].type);
  }
  std::string error = {};
  if (!TypeCheckCall(*desc, argTypes, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  // The slice is spelled into the pool after the expression exists, so an AddExpr failure leaves
  // no orphaned operands behind.
  const auto poolOffset = ir.operandPool.size();
  const auto result = AddExpr(
      IRExpr(desc->returnType,
             CallData{op, static_cast<uint32_t>(poolOffset), static_cast<uint8_t>(args.size())}),
      std::move(debugName));
  if (result == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  ir.operandPool.insert(ir.operandPool.end(), args.begin(), args.end());
  return Anchor(result);
}

namespace {
/// The spelling the IR value and the text printers carry for one builtin. The per-language
/// spelling table arrives with the backend traits; for now every text language uses the GL name.
const char* BuiltinSpelling(IRBuiltin builtin) {
  switch (builtin) {
    case IRBuiltin::FragCoord:
      return "gl_FragCoord";
  }
  return "";
}
}  // namespace

ValueID ProgramIRBuilder::CreateBuiltin(IRBuiltin builtin) {
  if (builtin != IRBuiltin::FragCoord) {
    MarkFailed("a builtin read names a builtin the IR does not carry");
    return INVALID_VALUE_ID;
  }
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("a builtin read belongs to the fragment stage");
    return INVALID_VALUE_ID;
  }
  return AddExpr(IRExpr(SLType::Float4, BuiltinData{builtin}), BuiltinSpelling(builtin));
}

ValueID ProgramIRBuilder::CreateTextureSample(ValueID sampler, ValueID coordinate,
                                              std::string debugName) {
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("an implicit-lod texture read belongs to the fragment stage");
    return INVALID_VALUE_ID;
  }
  if (!CheckVisible(sampler, "texture read sampler") ||
      !CheckVisible(coordinate, "texture read coordinate")) {
    return INVALID_VALUE_ID;
  }
  SLType type = SLType::Void;
  std::string error = {};
  if (!TypeCheckSample(ir.values[sampler].type, ir.values[coordinate].type, &type, &error)) {
    MarkFailed(std::move(error));
    return INVALID_VALUE_ID;
  }
  // The name lands on the local the read is anchored into, which is the value every later
  // reference spells; the expression behind it expands nowhere.
  return Anchor(
      AddExpr(IRExpr(type, SampleData{{sampler, coordinate}, ir.values[sampler].type}), debugName),
      debugName);
}

ValueID ProgramIRBuilder::FindAttribute(const std::string& name) const {
  for (const auto& attribute : ir.interface.attributes) {
    if (attribute.name == name) {
      return attribute.value;
    }
  }
  return INVALID_VALUE_ID;
}

ValueID ProgramIRBuilder::FindUniform(const std::string& name) const {
  for (const auto& uniform : ir.interface.uniforms) {
    if (uniform.name == name) {
      return uniform.value;
    }
  }
  return INVALID_VALUE_ID;
}

const UniformIR* ProgramIRBuilder::FindUniformByValue(ValueID id) const {
  for (const auto& uniform : ir.interface.uniforms) {
    if (uniform.value == id) {
      return &uniform;
    }
  }
  return nullptr;
}

ValueID ProgramIRBuilder::Index(ValueID array, ValueID index) {
  if (!CheckVisible(array, "array element array") || !CheckVisible(index, "array element index")) {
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
  const auto& indexValue = ir.values[index];
  if (indexValue.kind == IRValueKind::Constant && indexValue.definingExpr < ir.exprs.size()) {
    if (const auto* constant = ExprData<IntConstantData>(ir.exprs[indexValue.definingExpr])) {
      if (constant->bits >= uniform->count) {
        MarkFailed("an array element index is outside the uniform array");
        return INVALID_VALUE_ID;
      }
    }
  }
  return AddExpr(IRExpr(uniform->type, IndexData{{array, index}}), std::string());
}

void ProgramIRBuilder::SetStage(ShaderStage stage) {
  // A loop belongs to one stage's list, so a switch inside a loop body would leave the begin and
  // the end in different lists. Refusing it here keeps every loop paired at all times.
  if (!openBlocks.empty()) {
    MarkFailed("the stage cannot change inside a loop or a branch");
    return;
  }
  if (Failed()) {
    return;
  }
  currentStage = stage;
}

void ProgramIRBuilder::MarkStageRole(ValueID value, IRStageRole role) {
  if (Failed()) {
    return;
  }
  if (value == INVALID_VALUE_ID || value >= ir.values.size()) {
    MarkFailed("a stage role was marked on an invalid value");
    return;
  }
  // A stage owns one value per role. Two values carrying one role would both print to the same
  // stage target and the second store would silently overwrite the first, so the duplicate is
  // refused where the role is assigned rather than where the writes later collide.
  if (role != IRStageRole::None) {
    const auto stage = ir.values[value].stage;
    for (const auto& existing : ir.values) {
      if (existing.id != value && existing.stage == stage && existing.role == role) {
        MarkFailed("the stage already has a value with this role");
        return;
      }
    }
  }
  ir.values[value].role = role;
}

bool ProgramIRBuilder::CheckLoopStep(ValueID step, std::string* error) const {
  const auto& value = ir.values[step];
  if (value.type != SLType::Int || value.definingExpr == INVALID_EXPR_ID) {
    *error = "a loop step must be an int constant so termination can be proven";
    return false;
  }
  const auto* constant = std::get_if<IntConstantData>(&ir.exprs[value.definingExpr].data);
  if (constant == nullptr) {
    *error = "a loop step must be an int constant so termination can be proven";
    return false;
  }
  // Zero never advances and a negative step only decreases the counter under a <= test, so both
  // run forever once the body is entered and IR has no break to leave early.
  if (constant->bits == 0 || (constant->bits & 0x80000000u) != 0) {
    *error = "a loop step must be a positive int constant";
    return false;
  }
  return true;
}

bool ProgramIRBuilder::WritesLoopCounter(ValueID value) const {
  if (value == INVALID_VALUE_ID) {
    return false;
  }
  for (const auto& open : openBlocks) {
    if (open.kind != IRStatementKind::ForLoopBegin) {
      continue;
    }
    const auto& statements = ir.StatementsOf(open.stage);
    if (open.index < statements.size() && statements[open.index].loopCounter == value) {
      return true;
    }
  }
  return false;
}

ValueID ProgramIRBuilder::BeginForLoop(ValueID init, ValueID bound, ValueID step,
                                       const std::string& counterName) {
  if (Failed()) {
    return INVALID_VALUE_ID;
  }
  if (!CheckVisible(init, "loop initial value") || !CheckVisible(bound, "loop bound") ||
      !CheckVisible(step, "loop step")) {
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
  auto& statements = ir.StatementsOf(currentStage);
  if (!CanAppend(statements.size())) {
    MarkFailed("the IR statement table is full");
    return INVALID_VALUE_ID;
  }
  IRStatement statement = {};
  statement.kind = IRStatementKind::ForLoopBegin;
  statement.loopInit = init;
  statement.loopBound = bound;
  statement.loopStep = step;
  const auto beginIndex = static_cast<uint32_t>(statements.size());
  statements.push_back(std::move(statement));
  openBlocks.push_back({currentStage, beginIndex, IRStatementKind::ForLoopBegin});
  // The counter is created inside its own loop, so the body reads it by id and a reference from
  // outside the loop cannot name it at all.
  const auto counter = CreateValue(SLType::Int, Precision::High, IRValueKind::Local, counterName);
  if (counter == INVALID_VALUE_ID) {
    openBlocks.pop_back();
    statements.pop_back();
    return INVALID_VALUE_ID;
  }
  statements[beginIndex].loopCounter = counter;
  return counter;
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

void ProgramIRBuilder::EndForLoop() {
  if (Failed()) {
    return;
  }
  if (openBlocks.empty()) {
    MarkFailed("a for loop end has no matching begin");
    return;
  }
  if (openBlocks.back().kind != IRStatementKind::ForLoopBegin) {
    MarkFailed("a for loop end has no matching begin");
    return;
  }
  const auto loopStage = openBlocks.back().stage;
  auto& statements = ir.StatementsOf(loopStage);
  if (!CanAppend(statements.size())) {
    MarkFailed("the IR statement table is full");
    return;
  }
  openBlocks.pop_back();
  IRStatement statement = {};
  statement.kind = IRStatementKind::ForLoopEnd;
  statements.push_back(std::move(statement));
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

bool ProgramIRBuilder::BeginIf(IRConditionOp op, ValueID left, ValueID right) {
  if (Failed()) {
    return false;
  }
  if (!CheckConditionTest(op, left, right, "branch test")) {
    return false;
  }
  auto& statements = ir.StatementsOf(currentStage);
  if (!CanAppend(statements.size())) {
    MarkFailed("the IR statement table is full");
    return false;
  }
  IRStatement statement = {};
  statement.kind = IRStatementKind::IfBegin;
  statement.condOp = op;
  statement.src = left;
  statement.condRight = right;
  openBlocks.push_back(
      {currentStage, static_cast<uint32_t>(statements.size()), IRStatementKind::IfBegin});
  statements.push_back(std::move(statement));
  return true;
}

void ProgramIRBuilder::EndIf() {
  if (Failed()) {
    return;
  }
  if (openBlocks.empty() || openBlocks.back().kind != IRStatementKind::IfBegin) {
    MarkFailed("a branch end has no matching begin");
    return;
  }
  const auto branchStage = openBlocks.back().stage;
  auto& statements = ir.StatementsOf(branchStage);
  if (!CanAppend(statements.size())) {
    MarkFailed("the IR statement table is full");
    return;
  }
  openBlocks.pop_back();
  IRStatement statement = {};
  statement.kind = IRStatementKind::IfEnd;
  statements.push_back(std::move(statement));
}

ValueID ProgramIRBuilder::CreateConvert(ValueID source, SLType target) {
  if (!CheckVisible(source, "conversion source")) {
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
  return AddExpr(IRExpr(target, ConvertData{source}), std::string());
}

void ProgramIRBuilder::Assign(LValue dst, ValueID src) {
  if (Failed()) {
    return;
  }
  if (!CheckVisible(dst.base, "assignment destination") ||
      !CheckVisible(src, "assignment source")) {
    return;
  }
  const auto role = ir.values[dst.base].role;
  if (IsReadOnlyRole(role)) {
    MarkFailed("an assignment cannot write a stage output");
    return;
  }
  // A uniform, an attribute, a varying and a constant are interface values: the shell declares
  // them and the body only reads. A store to one would print as an assignment to a declaration the
  // stage does not own.
  if (ir.values[dst.base].kind != IRValueKind::Local) {
    MarkFailed("an assignment targets a value that is not a local");
    return;
  }
  // The counter is the loop's own state: a body store to it changes the iteration count or never
  // terminates, and no backend prints a phi for it.
  if (WritesLoopCounter(dst.base)) {
    MarkFailed("an assignment writes a loop counter");
    return;
  }
  std::string error = {};
  if (!TypeCheckAssign(ir.values[dst.base].type, dst.swizzle, ir.values[src].type, &error)) {
    MarkFailed(std::move(error));
    return;
  }
  IRStatement statement = {};
  statement.kind = IRStatementKind::Assign;
  statement.dst = std::move(dst);
  statement.src = src;
  ir.StatementsOf(currentStage).push_back(std::move(statement));
}

void ProgramIRBuilder::SetOutputSwizzle(std::string swizzle) {
  outputSwizzle = std::move(swizzle);
}

void ProgramIRBuilder::StoreOutput(ValueID dst, ValueID src) {
  if (Failed()) {
    return;
  }
  if (!CheckVisible(dst, "output store destination") || !CheckVisible(src, "output store source")) {
    return;
  }
  const auto role = ir.values[dst].role;
  if (role == IRStageRole::FragmentOutput) {
    if (currentStage != ShaderStage::Fragment) {
      MarkFailed("the fragment color output is written from the vertex stage");
      return;
    }
    if (!outputSwizzle.empty()) {
      src = CreateSwizzle(src, outputSwizzle);
      if (src == INVALID_VALUE_ID) {
        return;
      }
    }
  } else if (role == IRStageRole::VertexPosition) {
    if (currentStage != ShaderStage::Vertex) {
      MarkFailed("the clip-space position is written from the fragment stage");
      return;
    }
  } else if (role == IRStageRole::DestinationColor) {
    // The shell binds and writes the framebuffer fetch; a body store would target a declaration the
    // stage does not own, and the plain assign below would let it through.
    MarkFailed("the fetched destination color is read only");
    return;
  }
  if (role != IRStageRole::FragmentOutput && role != IRStageRole::VertexPosition) {
    // A value without a stage-output role has no framebuffer target, so the write is an ordinary
    // local store and passes the same checks Assign enforces instead of bypassing them.
    if (ir.values[dst].kind != IRValueKind::Local) {
      MarkFailed("an output store without a stage role targets a value that is not a local");
      return;
    }
    if (WritesLoopCounter(dst)) {
      MarkFailed("an output store writes a loop counter");
      return;
    }
  }
  // The role decides where the write lands. A value without a stage-output role has no
  // framebuffer target, so the write is an ordinary local store; treating it as an output is
  // what let a program ship with no color write at all.
  const bool isStageOutput =
      role == IRStageRole::FragmentOutput || role == IRStageRole::VertexPosition;
  std::string shapeError = {};
  const SwizzleMask wholeValue = {};
  if (!TypeCheckAssign(ir.values[dst].type, wholeValue, ir.values[src].type, &shapeError)) {
    MarkFailed("an output store writes a value of another type: " + shapeError);
    return;
  }
  IRStatement statement = {};
  statement.kind = isStageOutput ? IRStatementKind::StoreOutput : IRStatementKind::Assign;
  statement.dst.base = dst;
  statement.src = src;
  ir.StatementsOf(currentStage).push_back(std::move(statement));
}

void ProgramIRBuilder::CreateDiscard(ValueID condition) {
  if (Failed()) {
    return;
  }
  if (!CheckVisible(condition, "discard condition")) {
    return;
  }
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("a discard belongs to the fragment stage");
    return;
  }
  const auto conditionType = ir.values[condition].type;
  if (conditionType != SLType::Float3 && conditionType != SLType::Float4) {
    MarkFailed("a discard condition must be a three or four component float value");
    return;
  }
  IRStatement statement = {};
  statement.kind = IRStatementKind::Discard;
  statement.src = condition;
  ir.StatementsOf(currentStage).push_back(std::move(statement));
}

void ProgramIRBuilder::CreateDiscardWhen(ValueID condition) {
  CreateDiscardWhen(IRConditionOp::GreaterThanZero, condition, INVALID_VALUE_ID);
}

void ProgramIRBuilder::CreateDiscardWhen(IRConditionOp op, ValueID left, ValueID right) {
  if (Failed()) {
    return;
  }
  if (currentStage != ShaderStage::Fragment) {
    MarkFailed("a conditional discard belongs to the fragment stage");
    return;
  }
  if (!CheckConditionTest(op, left, right, "conditional discard test")) {
    return;
  }
  IRStatement statement = {};
  statement.kind = IRStatementKind::DiscardWhen;
  statement.condOp = op;
  statement.src = left;
  statement.condRight = right;
  ir.StatementsOf(currentStage).push_back(std::move(statement));
}

void ProgramIRBuilder::CreateBreakWhen(ValueID condition) {
  CreateBreakWhen(IRConditionOp::GreaterThanZero, condition, INVALID_VALUE_ID);
}

void ProgramIRBuilder::CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right) {
  if (Failed()) {
    return;
  }
  bool insideLoop = false;
  for (const auto& open : openBlocks) {
    insideLoop = insideLoop || open.kind == IRStatementKind::ForLoopBegin;
  }
  if (!insideLoop) {
    MarkFailed("a break has no open loop to leave");
    return;
  }
  if (!CheckConditionTest(op, left, right, "conditional break test")) {
    return;
  }
  IRStatement statement = {};
  statement.kind = IRStatementKind::BreakWhen;
  statement.condOp = op;
  statement.src = left;
  statement.condRight = right;
  ir.StatementsOf(currentStage).push_back(std::move(statement));
}

void ProgramIRBuilder::StoreVarying(LValue dst, ValueID src) {
  if (Failed()) {
    return;
  }
  // The stage rule comes first: a varying store from the fragment stage is the more specific
  // mistake, and the operands are usually vertex values whose stage error would mask it.
  if (currentStage != ShaderStage::Vertex) {
    MarkFailed("a varying is only written from the vertex stage");
    return;
  }
  if (!CheckVisible(dst.base, "varying store") || !CheckVisible(src, "varying source")) {
    return;
  }
  if (ir.values[dst.base].kind != IRValueKind::Varying) {
    MarkFailed("a varying store targets a value that is not a varying");
    return;
  }
  if (dst.swizzle.count != 0) {
    // The text shells and the SPIR-V builder write a varying as one interface value; a component
    // store would need a second lowering path and currently has no caller.
    MarkFailed("a varying store cannot write a component selection");
    return;
  }
  std::string shapeError = {};
  if (!TypeCheckAssign(ir.values[dst.base].type, dst.swizzle, ir.values[src].type, &shapeError)) {
    MarkFailed("a varying store writes a value of another type: " + shapeError);
    return;
  }
  IRStatement statement = {};
  statement.kind = IRStatementKind::StoreVarying;
  statement.dst = std::move(dst);
  statement.src = src;
  ir.StatementsOf(currentStage).push_back(std::move(statement));
}

}  // namespace tgfx
