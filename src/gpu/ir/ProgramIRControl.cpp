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

#include "gpu/ir/IRTypeRules.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {
// ── Effects ───────────────────────────────────────────────────────────────────────────────────

void ProgramIRBuilder::StoreColorOutput(ValueID src) {
  if (state.stage != ShaderStage::Fragment) {
    state.Fail("the color output is written from the vertex stage");
    return;
  }
  if (!values.CheckType(src, SLType::Float4, "color output source")) {
    return;
  }
  if (!state.outputSwizzle.empty()) {
    src = values.CreateSwizzle(src, state.outputSwizzle, {});
    if (src == INVALID_VALUE_ID) {
      return;
    }
  }
  values.AddEffectNode(IRNodeKind::StoreColorOutput, {src}, 0);
}

void ProgramIRBuilder::StorePosition(ValueID src) {
  if (state.stage != ShaderStage::Vertex) {
    state.Fail("the clip-space position is written from the fragment stage");
    return;
  }
  if (!values.CheckType(src, SLType::Float4, "clip-space position source")) {
    return;
  }
  values.AddEffectNode(IRNodeKind::StorePosition, {src}, 0);
}

void ProgramIRBuilder::StoreVarying(ValueID varying, ValueID src) {
  if (state.stage != ShaderStage::Vertex) {
    state.Fail("a varying is only written from the vertex stage");
    return;
  }
  if (!values.CheckOperand(varying, "varying store") ||
      !values.CheckOperand(src, "varying source")) {
    return;
  }
  if (state.ir.values[varying].kind != IRValueKind::Varying) {
    state.Fail("a varying store targets a value that is not a varying");
    return;
  }
  if (state.ir.values[varying].type != state.ir.values[src].type) {
    state.Fail("a varying store writes a value of another type");
    return;
  }
  state.ir.values[varying].flags |= VaryingStored;
  values.AddEffectNode(IRNodeKind::StoreVarying, {varying, src}, 0);
}

void ProgramIRBuilder::CreateDiscard(ValueID condition) {
  if (state.stage != ShaderStage::Fragment) {
    state.Fail("a discard belongs to the fragment stage");
    return;
  }
  if (!values.CheckOperand(condition, "discard condition")) {
    return;
  }
  const auto type = state.ir.values[condition].type;
  if (type != SLType::Float3 && type != SLType::Float4) {
    state.Fail("a discard condition must be a three or four component float value");
    return;
  }
  values.AddEffectNode(IRNodeKind::Discard, {condition}, 0);
}

void ProgramIRBuilder::CreateDiscardWhen(IRConditionOp op, ValueID left, ValueID right) {
  if (state.stage != ShaderStage::Fragment) {
    state.Fail("a conditional discard belongs to the fragment stage");
    return;
  }
  if (!values.CheckConditionTest(op, left, right, "conditional discard test")) {
    return;
  }
  std::vector<ValueID> operands = {left};
  if (op != IRConditionOp::GreaterThanZero) {
    operands.push_back(right);
  }
  values.AddEffectNode(IRNodeKind::DiscardWhen, operands, static_cast<uint32_t>(op));
}

bool ProgramIRBuilder::CheckLoopStep(ValueID step, std::string* error) const {
  const auto* node = state.ir.NodeOf(step);
  if (node == nullptr || node->kind != IRNodeKind::ConstInt) {
    *error = "a loop step must be a positive int constant";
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

// The region owns its inputs until finish publishes the results in the parent scope.
ProgramIRBuilder::Region::Region(ProgramIRBuilder* owner, ValueID init, ValueID bound, ValueID step,
                                 const std::string& name, std::vector<ValueID> inputs)
    : builder(owner), initial(std::move(inputs)) {
  if (!builder) {
    return;
  }
  auto& values = builder->values;
  auto& state = builder->state;
  if (state.Failed() || !values.CheckOperand(init, "loop initial value") ||
      !values.CheckOperand(bound, "loop bound") || !values.CheckOperand(step, "loop step")) {
    return;
  }
  std::string error;
  if (!TypeCheckLoopHeader(state.ir.values[init].type, state.ir.values[bound].type,
                           state.ir.values[step].type, &error) ||
      !builder->CheckLoopStep(step, &error)) {
    state.Fail(std::move(error));
    return;
  }
  if (initial.size() > 31) {
    state.Fail("too many loop arguments for the yield mask");
    return;
  }
  if (!checkInputs()) {
    return;
  }
  begin = values.AddEffectNode(IRNodeKind::ForBegin, {}, 0);
  if (begin == INVALID_NODE) {
    return;
  }
  state.openRegions.push_back(begin);
  outer = builder->currentLoop;
  builder->currentLoop = this;
  counterValue =
      values.AddValueNode(IRNodeKind::LoopCounter, SLType::Int, {}, 0, Precision::High, name);
  if (counterValue == INVALID_VALUE_ID) {
    return;
  }
  auto& stage = state.Stage();
  stage.nodes[state.ir.values[counterValue].node].temp = state.nextTemp++;
  std::vector<ValueID> header = {init, bound, step};
  for (auto id : initial) {
    auto arg = values.AddValueNode(IRNodeKind::LoopArg, state.ir.values[id].type, {id}, 0,
                                   Precision::High, {});
    if (arg == INVALID_VALUE_ID) {
      return;
    }
    stage.nodes[state.ir.values[arg].node].temp = state.nextTemp++;
    header.push_back(arg);
  }
  auto& node = stage.nodes[begin];
  node.operandOffset = values.AppendOperands(header);
  node.operandCount = static_cast<uint8_t>(header.size());
  for (size_t i = 0; i < LOOP_HEADER_FIXED_OPERANDS; ++i) {
    values.NoteUse(header[i]);
  }
}

ProgramIRBuilder::Region::Region(ProgramIRBuilder* owner, IRConditionOp op, ValueID left,
                                 ValueID right, std::vector<ValueID> inputs)
    : builder(owner), initial(std::move(inputs)) {
  if (!builder || builder->Failed() ||
      !builder->values.CheckConditionTest(op, left, right, "branch test") || !checkInputs()) {
    return;
  }
  std::vector<ValueID> operands = {left};
  if (op != IRConditionOp::GreaterThanZero) {
    operands.push_back(right);
  }
  operands.insert(operands.end(), initial.begin(), initial.end());
  begin = builder->values.AddEffectNode(IRNodeKind::IfBegin, operands, static_cast<uint32_t>(op));
  if (opened()) {
    builder->state.openRegions.push_back(begin);
  }
}

bool ProgramIRBuilder::Region::checkInputs() {
  for (auto id : initial) {
    if (!builder->values.CheckOperand(id, "region input")) {
      return false;
    }
    if (SLTypeInfoOf(builder->IR().values[id].type).sampler) {
      builder->MarkFailed("a region cannot carry a sampler");
      return false;
    }
  }
  return true;
}

bool ProgramIRBuilder::Region::checkOutputs(const std::vector<ValueID>& outputs) {
  if (initial.size() != outputs.size()) {
    builder->MarkFailed("region result count does not match inputs");
    return false;
  }
  for (size_t k = 0; k < outputs.size(); ++k) {
    if (!builder->values.CheckType(outputs[k], builder->IR().values[initial[k]].type,
                                   "region result")) {
      return false;
    }
  }
  return true;
}

ValueID ProgramIRBuilder::Region::argument(size_t k) const {
  if (!builder) {
    return INVALID_VALUE_ID;
  }
  if (!opened() || builder->Failed() || counterValue == INVALID_VALUE_ID || k >= initial.size()) {
    builder->MarkFailed("invalid loop argument");
    return INVALID_VALUE_ID;
  }
  const auto& stage = builder->state.Stage();
  return OperandsOf(stage, stage.nodes[begin])[LOOP_HEADER_FIXED_OPERANDS + k];
}

ProgramIRBuilder::Region::~Region() {
  if (opened()) {
    finish({});
  }
}

std::vector<ValueID> ProgramIRBuilder::Region::finish(const std::vector<ValueID>& outputs) {
  if (!builder) {
    return {};
  }
  auto& state = builder->state;
  if (!opened() || state.Scope() != begin) {
    state.Fail("region closed out of order");
    return {};
  }
  auto& stage = state.Stage();
  const auto start = begin;
  const bool loop = stage.nodes[start].kind == IRNodeKind::ForBegin;
  if (loop) {
    builder->currentLoop = outer;
  }
  if (!state.Failed()) {
    checkOutputs(outputs);
  }
  state.openRegions.pop_back();
  begin = INVALID_NODE;
  if (state.Failed()) {
    return {};
  }
  auto& values = builder->values;
  auto end = values.AddEffectNode(loop ? IRNodeKind::ForEnd : IRNodeKind::IfEnd, outputs,
                                  loop ? (1u << outputs.size()) - 1u : 0u);
  if (end == INVALID_NODE) {
    return {};
  }
  stage.nodes[start].link = end;
  std::vector<ValueID> results;
  results.reserve(initial.size());
  for (size_t k = 0; k < initial.size(); ++k) {
    std::vector<ValueID> incoming = {initial[k], outputs[k]};
    for (auto exit : exits) {
      const auto& node = stage.nodes[exit];
      incoming.push_back(OperandsOf(stage, node)[ConditionOperandCount(node) + k]);
    }
    auto result = values.AddValueNode(loop ? IRNodeKind::LoopResult : IRNodeKind::IfMerge,
                                      state.ir.values[initial[k]].type, incoming,
                                      static_cast<uint32_t>(k), Precision::High, {});
    if (result == INVALID_VALUE_ID) {
      return {};
    }
    auto& def = stage.nodes[state.ir.values[result].node];
    if (loop) {
      auto arg = OperandsOf(stage, stage.nodes[start])[LOOP_HEADER_FIXED_OPERANDS + k];
      def.temp = stage.nodes[state.ir.values[arg].node].temp;
    } else {
      def.temp = state.nextTemp++;
    }
    results.push_back(result);
  }
  return results;
}

void ProgramIRBuilder::CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right,
                                       const std::vector<ValueID>& exit) {
  if (Failed()) {
    return;
  }
  if (!currentLoop) {
    MarkFailed("a break has no open loop to leave");
    return;
  }
  if (!values.CheckConditionTest(op, left, right, "conditional break test") ||
      !currentLoop->checkOutputs(exit)) {
    return;
  }
  std::vector<ValueID> operands = {left};
  if (op != IRConditionOp::GreaterThanZero) {
    operands.push_back(right);
  }
  operands.insert(operands.end(), exit.begin(), exit.end());
  auto node = values.AddEffectNode(IRNodeKind::BreakWhen, operands, static_cast<uint32_t>(op));
  if (node != INVALID_NODE) {
    currentLoop->exits.push_back(node);
  }
}

}  // namespace tgfx
