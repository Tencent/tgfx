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

#include "gpu/ir/ProgramIRControl.h"
#include <algorithm>
#include "gpu/ir/IRTypeRules.h"

namespace tgfx {
namespace {

// A loop carries at most this many slot arguments: ForEnd records which of them changed in a bit
// mask, and a branch's merge list travels in IfBegin's operand pool.
constexpr size_t MAX_LOOP_ARGUMENTS = 31;

bool IsSamplerType(SLType type) {
  return type == SLType::Texture2DSampler || type == SLType::TextureExternalSampler ||
         type == SLType::Texture2DRectSampler;
}

std::string SlotLabel(const std::string& debugName, uint32_t slot) {
  return debugName.empty() ? "slot " + std::to_string(slot) : "the slot '" + debugName + "'";
}

}  // namespace

ProgramIRControl::ProgramIRControl(ProgramIRState* state, ProgramIRValues* values)
    : state(state), values(values) {
}

void ProgramIRControl::NoteAssigned(SlotID slot) {
  for (auto& open : openIfs) {
    open.dirty[slot] = 1;
  }
  for (auto& open : openLoops) {
    open.dirty[slot] = 1;
  }
}

// ── Slots ─────────────────────────────────────────────────────────────────────────────────────

ProgramIRControl::SlotID ProgramIRControl::CreateSlot(SLType type, std::string debugName) {
  if (state->Failed()) {
    return 0;
  }
  if (IsSamplerType(type) || type == SLType::Void) {
    state->Fail(std::string("a slot cannot hold ") + SLTypeName(type));
    return 0;
  }
  Slot slot = {};
  slot.type = type;
  const auto width = SLTypeComponentCount(type);
  slot.width = width == 0 ? 1 : static_cast<uint8_t>(width);
  slot.debugName = std::move(debugName);
  slot.createdAt = static_cast<uint32_t>(state->ConstantStage().nodes.size());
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

ValueID ProgramIRControl::ValueOf(const SlotState& slotState, SLType type, uint8_t width) {
  bool same = true;
  for (uint8_t component = 1; component < width; ++component) {
    same = same && slotState.components[component] == slotState.components[0];
  }
  if (same) {
    return slotState.components[0];
  }
  // A loop header hands a vector slot the same whole-vector argument in every component. A write
  // to one component inside the loop then leaves the slot with components of different widths, so
  // a component that still carries the whole vector is narrowed to the component it stands for
  // before the slot's value is rebuilt.
  SlotState narrowed = slotState;
  for (uint8_t component = 0; component < width; ++component) {
    const auto value = narrowed.components[component];
    if (value != INVALID_VALUE_ID && SLTypeComponentCount(state->ir.values[value].type) > 1) {
      SwizzleMask pick = {};
      pick.count = 1;
      pick.components[0] = component;
      const auto part = values->CreateSwizzle(value, pick, {});
      if (part == INVALID_VALUE_ID) {
        return INVALID_VALUE_ID;
      }
      narrowed.components[component] = part;
    }
  }
  std::vector<ValueID> operands(narrowed.components, narrowed.components + width);
  return values->CreateConstruct(type, operands);
}

ValueID ProgramIRControl::ReadSlot(SlotID slot) {
  if (state->Failed() || slot >= slots.size()) {
    state->Fail("a read names a slot the program does not carry");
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
    state->Fail(SlotLabel(entry.debugName, slot) + std::string(" is read before its component ") +
                missing + " is assigned");
    return INVALID_VALUE_ID;
  }
  return ValueOf(entry.state, entry.type, entry.width);
}

void ProgramIRControl::AssignSlot(SlotID slot, ValueID value) {
  if (state->Failed() || slot >= slots.size()) {
    state->Fail("an assignment names a slot the program does not carry");
    return;
  }
  auto& entry = slots[slot];
  if (!values->CheckType(value, entry.type, "assignment source")) {
    return;
  }
  for (uint8_t component = 0; component < entry.width; ++component) {
    entry.state.components[component] = value;
  }
  entry.state.assignedMask = static_cast<uint8_t>((1u << entry.width) - 1u);
  NoteAssigned(slot);
}

void ProgramIRControl::AssignSlotComponent(SlotID slot, const SwizzleMask& mask, ValueID value) {
  if (state->Failed() || slot >= slots.size()) {
    state->Fail("an assignment names a slot the program does not carry");
    return;
  }
  auto& entry = slots[slot];
  if (mask.count == 0 || mask.count > 4) {
    state->Fail("a component assignment selects one to four components");
    return;
  }
  for (size_t index = 0; index < mask.count; ++index) {
    if (mask.components[index] >= entry.width) {
      state->Fail(SlotLabel(entry.debugName, slot) + " has no component the assignment selects");
      return;
    }
    for (size_t other = index + 1; other < mask.count; ++other) {
      if (mask.components[index] == mask.components[other]) {
        state->Fail("an assignment writes one component twice");
        return;
      }
    }
  }
  const auto componentType = VectorTypeOf(FamilyOf(entry.type), mask.count);
  if (!values->CheckType(value, componentType, "component assignment source")) {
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
      entry.state.components[component] = values->CreateSwizzle(value, pick, {});
      entry.state.assignedMask |= static_cast<uint8_t>(1u << component);
    }
  }
  NoteAssigned(slot);
}

// ── Effects ───────────────────────────────────────────────────────────────────────────────────

void ProgramIRControl::StoreColorOutput(ValueID src) {
  if (state->stage != ShaderStage::Fragment) {
    state->Fail("the color output is written from the vertex stage");
    return;
  }
  if (!values->CheckType(src, SLType::Float4, "color output source")) {
    return;
  }
  if (!state->outputSwizzle.empty()) {
    src = values->CreateSwizzle(src, state->outputSwizzle, {});
    if (src == INVALID_VALUE_ID) {
      return;
    }
  }
  values->AddEffectNode(IRNodeKind::StoreColorOutput, {src}, 0);
}

void ProgramIRControl::StorePosition(ValueID src) {
  if (state->stage != ShaderStage::Vertex) {
    state->Fail("the clip-space position is written from the fragment stage");
    return;
  }
  if (!values->CheckType(src, SLType::Float4, "clip-space position source")) {
    return;
  }
  values->AddEffectNode(IRNodeKind::StorePosition, {src}, 0);
}

void ProgramIRControl::StoreVarying(ValueID varying, ValueID src) {
  if (state->stage != ShaderStage::Vertex) {
    state->Fail("a varying is only written from the vertex stage");
    return;
  }
  if (!values->CheckOperand(varying, "varying store") ||
      !values->CheckOperand(src, "varying source")) {
    return;
  }
  if (state->ir.values[varying].kind != IRValueKind::Varying) {
    state->Fail("a varying store targets a value that is not a varying");
    return;
  }
  if (state->ir.values[varying].type != state->ir.values[src].type) {
    state->Fail("a varying store writes a value of another type");
    return;
  }
  state->ir.values[varying].flags |= VaryingStored;
  values->AddEffectNode(IRNodeKind::StoreVarying, {varying, src}, 0);
}

void ProgramIRControl::CreateDiscard(ValueID condition) {
  if (state->stage != ShaderStage::Fragment) {
    state->Fail("a discard belongs to the fragment stage");
    return;
  }
  if (!values->CheckOperand(condition, "discard condition")) {
    return;
  }
  const auto type = state->ir.values[condition].type;
  if (type != SLType::Float3 && type != SLType::Float4) {
    state->Fail("a discard condition must be a three or four component float value");
    return;
  }
  values->AddEffectNode(IRNodeKind::Discard, {condition}, 0);
}

void ProgramIRControl::CreateDiscardWhen(IRConditionOp op, ValueID left, ValueID right) {
  if (state->stage != ShaderStage::Fragment) {
    state->Fail("a conditional discard belongs to the fragment stage");
    return;
  }
  if (!values->CheckConditionTest(op, left, right, "conditional discard test")) {
    return;
  }
  std::vector<ValueID> operands = {left};
  if (op != IRConditionOp::GreaterThanZero) {
    operands.push_back(right);
  }
  values->AddEffectNode(IRNodeKind::DiscardWhen, operands, static_cast<uint32_t>(op));
}

void ProgramIRControl::CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right) {
  if (openLoops.empty()) {
    state->Fail("a break has no open loop to leave");
    return;
  }
  if (!values->CheckConditionTest(op, left, right, "conditional break test")) {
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
  const auto node =
      values->AddEffectNode(IRNodeKind::BreakWhen, operands, static_cast<uint32_t>(op));
  if (node != INVALID_NODE) {
    loop.breakNodes.push_back(node);
  }
}

// ── Control ───────────────────────────────────────────────────────────────────────────────────

bool ProgramIRControl::CheckLoopStep(ValueID step, std::string* error) const {
  if (step == INVALID_VALUE_ID || step >= state->ir.values.size()) {
    *error = "a loop step must be a positive int constant so termination can be proven";
    return false;
  }
  const auto* node = state->ir.NodeOf(step);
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

ValueID ProgramIRControl::BeginForLoop(ValueID init, ValueID bound, ValueID step,
                                       const std::string& counterName) {
  if (state->Failed()) {
    return INVALID_VALUE_ID;
  }
  if (!values->CheckOperand(init, "loop initial value") ||
      !values->CheckOperand(bound, "loop bound") || !values->CheckOperand(step, "loop step")) {
    return INVALID_VALUE_ID;
  }
  std::string error = {};
  if (!TypeCheckLoopHeader(state->ir.values[init].type, state->ir.values[bound].type,
                           state->ir.values[step].type, &error)) {
    state->Fail(std::move(error));
    return INVALID_VALUE_ID;
  }
  std::string stepError = {};
  if (!CheckLoopStep(step, &stepError)) {
    state->Fail(std::move(stepError));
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
    state->Fail("a loop carries more slots than one program may");
    return INVALID_VALUE_ID;
  }

  // The initials are read before the loop opens: a slot written component by component rebuilds its
  // value from those definitions, and that value belongs to the enclosing scope. Reading it after
  // the header node would append it inside the region, where the header that reads it cannot see it.
  std::vector<ValueID> initials = {};
  initials.reserve(loop.argSlots.size());
  for (const auto slot : loop.argSlots) {
    const auto& entry = slots[slot];
    const auto initial = ValueOf(entry.state, entry.type, entry.width);
    if (initial == INVALID_VALUE_ID) {
      return INVALID_VALUE_ID;
    }
    initials.push_back(initial);
  }

  std::vector<ValueID> headerOperands = {init, bound, step};
  const auto beginNode = values->AddEffectNode(IRNodeKind::ForBegin, {}, 0);
  if (beginNode == INVALID_NODE) {
    return INVALID_VALUE_ID;
  }
  loop.beginNode = beginNode;
  state->openRegions.push_back(beginNode);

  const auto counter = values->AddValueNode(IRNodeKind::LoopCounter, SLType::Int, {}, 0,
                                            Precision::High, counterName);
  if (counter == INVALID_VALUE_ID) {
    state->openRegions.pop_back();
    return INVALID_VALUE_ID;
  }
  // The counter lowers to a variable of its own, so it takes a temp number no argument shares.
  state->Stage().nodes[state->ir.values[counter].node].temp = state->nextTemp++;

  // Every slot that had a definition when the loop opened becomes a loop argument, so a read
  // inside the body sees the value of the previous iteration without the builder knowing yet
  // whether the body writes it. The header's operand list is filled in once the arguments exist.
  auto& list = state->Stage();
  size_t argumentIndex = 0;
  for (const auto slot : loop.argSlots) {
    auto& entry = slots[slot];
    const auto initial = initials[argumentIndex++];
    const auto arg = values->AddValueNode(IRNodeKind::LoopArg, entry.type, {initial}, 0,
                                          Precision::High, entry.debugName);
    if (arg == INVALID_VALUE_ID) {
      state->openRegions.pop_back();
      return INVALID_VALUE_ID;
    }
    list.nodes[state->ir.values[arg].node].temp = state->nextTemp++;
    for (uint8_t component = 0; component < entry.width; ++component) {
      entry.state.components[component] = arg;
    }
    loop.argInitials.push_back(initial);
    loop.argTemps.push_back(list.nodes[state->ir.values[arg].node].temp);
    headerOperands.push_back(arg);
  }
  auto& begin = list.nodes[beginNode];
  begin.operandOffset = values->AppendOperands(headerOperands);
  begin.operandCount = static_cast<uint8_t>(headerOperands.size());
  // The bounds join the node after its facts were recorded, and the text spells each of them in
  // the loop header.
  for (size_t k = 0; k < LOOP_HEADER_FIXED_OPERANDS; ++k) {
    ++state->ir.values[headerOperands[k]].uses;
  }
  openLoops.push_back(std::move(loop));
  return counter;
}

void ProgramIRControl::EndForLoop() {
  if (state->Failed() || openLoops.empty()) {
    if (!state->Failed()) {
      state->Fail("a for loop end has no matching begin");
    }
    return;
  }
  auto loop = std::move(openLoops.back());
  openLoops.pop_back();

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
      state->Fail(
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
    state->Fail(SlotLabel(slots[slot].debugName, static_cast<SlotID>(slot)) +
                " is first assigned inside the loop and has no value when it runs zero times");
    return;
  }
  // A slot created inside the loop lives and dies with it. Its definitions belong to the region
  // that is closing, so the state is cleared here: a later region must not save or read them.
  for (auto& entry : slots) {
    if (entry.createdAt > loop.beginNode) {
      entry.state = {};
    }
  }
  // The yields were read while the loop was still open: a slot whose components were written one by
  // one rebuilds its value from them, and those definitions belong to the loop body. The region
  // closes before the end node and the loop results are appended.
  state->openRegions.pop_back();

  const auto endNode = values->AddEffectNode(IRNodeKind::ForEnd, yields, changedMask);
  if (endNode != INVALID_NODE) {
    state->Stage().nodes[loop.beginNode].link = endNode;
  }
  if (state->Failed()) {
    return;
  }

  // The loop's result for a changed argument is what the slot holds on every path out: the value
  // it entered with when the loop ran zero times, the last yield when it ran out, and what each
  // break left behind.
  auto& list = state->Stage();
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
        values->AddValueNode(IRNodeKind::LoopResult, entry.type, operands,
                             static_cast<uint32_t>(index), Precision::High, entry.debugName);
    if (result == INVALID_VALUE_ID) {
      return;
    }
    list.nodes[state->ir.values[result].node].temp = loop.argTemps[index];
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

bool ProgramIRControl::BeginIf(IRConditionOp op, ValueID left, ValueID right) {
  if (state->Failed()) {
    return false;
  }
  if (!values->CheckConditionTest(op, left, right, "branch test")) {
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
  if (state->Failed()) {
    return false;
  }
  std::vector<ValueID> operands = {left};
  if (op != IRConditionOp::GreaterThanZero) {
    operands.push_back(right);
  }
  const auto beginNode =
      values->AddEffectNode(IRNodeKind::IfBegin, operands, static_cast<uint32_t>(op));
  if (beginNode == INVALID_NODE) {
    return false;
  }
  branch.beginNode = beginNode;
  state->openRegions.push_back(beginNode);
  openIfs.push_back(std::move(branch));
  return true;
}

void ProgramIRControl::EndIf() {
  if (state->Failed() || openIfs.empty()) {
    if (!state->Failed()) {
      state->Fail("a branch end has no matching begin");
    }
    return;
  }
  auto branch = std::move(openIfs.back());
  openIfs.pop_back();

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
      // on the path that skips the branch. Its definitions belong to the region that is closing,
      // so the state is cleared here: a later region must not save or read them.
      entry.state = {};
      continue;
    }
    const uint8_t required = static_cast<uint8_t>((1u << entry.width) - 1u);
    if (branch.savedValues[slot] == INVALID_VALUE_ID) {
      state->Fail(SlotLabel(entry.debugName, static_cast<SlotID>(slot)) +
                  " is first assigned inside the branch and has no value when the branch is "
                  "skipped");
      return;
    }
    if ((entry.state.assignedMask & required) != required) {
      state->Fail(SlotLabel(entry.debugName, static_cast<SlotID>(slot)) +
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
  // The merges are read here, while the branch is still open: a slot whose components were written
  // one by one rebuilds its value from them, and those definitions belong to the branch. The region
  // closes before the end node and the merge values are appended, so they carry the outer scope.
  state->openRegions.pop_back();
  if (state->Failed()) {
    return;
  }

  // The end node carries what the branch left in each changed slot, and the merges that follow it
  // carry both sides. The begin node learns its merges here, so a printer can declare each merge's
  // variable ahead of the branch.
  const auto endNode = values->AddEffectNode(IRNodeKind::IfEnd, thenValues, 0);
  if (endNode != INVALID_NODE) {
    state->Stage().nodes[branch.beginNode].link = endNode;
  }
  if (state->Failed()) {
    return;
  }
  auto& list = state->Stage();
  auto& begin = list.nodes[branch.beginNode];
  const auto existing = OperandsOf(list, begin);
  std::vector<ValueID> all(existing.begin(), existing.end());
  all.insert(all.end(), elseValues.begin(), elseValues.end());
  if (all.size() > UINT8_MAX) {
    state->Fail("a branch carries more values than one node can hold");
    return;
  }
  begin.operandOffset = values->AppendOperands(all);
  begin.operandCount = static_cast<uint8_t>(all.size());
  // The values the path that skips the branch carries join the node after its facts were recorded,
  // and the text spells each of them when it declares its merge's variable.
  for (const auto elseValue : elseValues) {
    ++state->ir.values[elseValue].uses;
  }

  for (size_t index = 0; index < mergedSlots.size(); ++index) {
    const auto slot = mergedSlots[index];
    auto& entry = slots[slot];
    const auto merge = values->AddValueNode(IRNodeKind::IfMerge, entry.type,
                                            {elseValues[index], thenValues[index]}, 0,
                                            Precision::High, entry.debugName);
    if (merge == INVALID_VALUE_ID) {
      return;
    }
    list.nodes[state->ir.values[merge].node].temp = state->nextTemp++;
    for (uint8_t component = 0; component < entry.width; ++component) {
      entry.state.components[component] = merge;
    }
  }
}

}  // namespace tgfx
