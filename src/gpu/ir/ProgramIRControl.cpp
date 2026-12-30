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
  if (varying >= state.ir.values.size() || state.ir.values[varying].kind != IRValueKind::Varying) {
    state.Fail("a varying store targets a value that is not a varying");
    return;
  }
  if (!values.CheckOperand(src, "varying source")) {
    return;
  }
  if (state.ir.values[varying].type != state.ir.values[src].type) {
    state.Fail("a varying store writes a value of another type");
    return;
  }
  if (state.openRegions.empty()) {
    state.ir.values[varying].flags |= VaryingStored;
  }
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
  values.AddConditionNode(IRNodeKind::DiscardWhen, op, left, right);
}

ProgramIRBuilder::Region::Region(ProgramIRBuilder* owner, ValueID init, ValueID bound,
                                 const std::string& name, ValueID input)
    : builder(owner), initial(input) {
  if (!builder || builder->Failed() || !checkInput()) {
    return;
  }
  auto& values = builder->values;
  auto& state = builder->state;
  if (!values.CheckOperand(init, "loop initial value") ||
      !values.CheckOperand(bound, "loop bound")) {
    return;
  }
  std::string error;
  if (!TypeCheckLoopHeader(state.ir.values[init].type, state.ir.values[bound].type, &error)) {
    state.Fail(std::move(error));
    return;
  }
  begin = values.AddEffectNode(IRNodeKind::ForBegin, {init, bound, initial}, 0);
  if (!opened()) {
    return;
  }
  state.openRegions.push_back(begin);
  counterValue =
      values.AddValueNode(IRNodeKind::LoopCounter, SLType::Int, {}, 0, Precision::High, name);
  if (counterValue != INVALID_VALUE_ID) {
    argumentValue = values.AddValueNode(IRNodeKind::LoopArg, state.ir.values[initial].type, {}, 0,
                                        Precision::High);
  }
}

ProgramIRBuilder::Region::Region(ProgramIRBuilder* owner, IRConditionOp op, ValueID left,
                                 ValueID right, ValueID fallback)
    : builder(owner), initial(fallback) {
  if (!builder || builder->Failed() ||
      !builder->values.CheckConditionTest(op, left, right, "branch test") || !checkInput()) {
    return;
  }
  begin = builder->values.AddConditionNode(IRNodeKind::IfBegin, op, left, right, initial);
  if (opened()) {
    builder->state.openRegions.push_back(begin);
  }
}

bool ProgramIRBuilder::Region::checkInput() {
  if (!builder->values.CheckOperand(initial, "region input")) {
    return false;
  }
  if (SLTypeInfoOf(builder->IR().values[initial].type).sampler) {
    builder->MarkFailed("a region cannot carry a sampler");
    return false;
  }
  return true;
}

ProgramIRBuilder::Region::~Region() {
  if (opened()) {
    finish(INVALID_VALUE_ID);
  }
}

ValueID ProgramIRBuilder::Region::finish(ValueID output) {
  if (!builder) {
    return INVALID_VALUE_ID;
  }
  auto& state = builder->state;
  if (!opened() || state.Scope() != begin) {
    state.Fail("region closed out of order");
    return INVALID_VALUE_ID;
  }
  const auto type = state.ir.values[initial].type;
  auto& values = builder->values;
  if (!state.Failed()) {
    values.CheckType(output, type, "region result");
  }
  state.openRegions.pop_back();
  const auto start = begin;
  begin = INVALID_NODE;
  if (state.Failed()) {
    return INVALID_VALUE_ID;
  }
  auto& stage = state.Stage();
  const bool loop = stage.nodes[start].kind == IRNodeKind::ForBegin;
  const auto end = values.AddEffectNode(loop ? IRNodeKind::ForEnd : IRNodeKind::IfEnd, {output}, 0);
  if (end == INVALID_NODE) {
    return INVALID_VALUE_ID;
  }
  stage.nodes[start].link = end;
  return values.AddValueNode(loop ? IRNodeKind::LoopResult : IRNodeKind::IfMerge, type, {}, 0,
                             Precision::High);
}

}  // namespace tgfx
