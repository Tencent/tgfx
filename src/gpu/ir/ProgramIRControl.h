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

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "gpu/ir/ProgramIRState.h"
#include "gpu/ir/ProgramIRValues.h"

namespace tgfx {

/// The slots, the control flow and the effect nodes of one program build. A slot stands for the
/// mutable variable a processor wants: it records each component's current definition, and a
/// branch or a loop closes with one merge value per changed slot, carrying what the slot holds on
/// the path that skipped the body and on the path that ran it. The effect nodes (outputs, varying
/// stores, discard and break) live here because they read the same scope and slot state.
class ProgramIRControl {
 public:
  using SlotID = uint32_t;

  ProgramIRControl(ProgramIRState* state, ProgramIRValues* values);

  // ── Slots ───────────────────────────────────────────────────────────────────────────────────

  /// Creates a slot of the given type: the single-assignment stand-in for a mutable variable.
  SlotID CreateSlot(SLType type, std::string debugName);

  /// Returns the slot's current definition.
  ValueID ReadSlot(SlotID slot);

  /// Defines the whole slot as the given value.
  void AssignSlot(SlotID slot, ValueID value);

  /// Defines the selected components of the slot.
  void AssignSlotComponent(SlotID slot, const SwizzleMask& mask, ValueID value);

  // ── Effects ─────────────────────────────────────────────────────────────────────────────────

  void StoreColorOutput(ValueID src);
  void StorePosition(ValueID src);
  void StoreVarying(ValueID varying, ValueID src);
  void CreateDiscard(ValueID condition);
  void CreateDiscardWhen(IRConditionOp op, ValueID left, ValueID right);
  void CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right);

  // ── Control ─────────────────────────────────────────────────────────────────────────────────

  /// Opens a loop and returns the counter the body reads, or INVALID_VALUE_ID when the loop could
  /// not be opened. EndForLoop closes it.
  ValueID BeginForLoop(ValueID init, ValueID bound, ValueID step, const std::string& counterName);
  void EndForLoop();

  /// Opens a branch whose body is the nodes created before EndIf. Returns false when the branch
  /// could not be opened, and an unopened branch closes nothing.
  bool BeginIf(IRConditionOp op, ValueID left, ValueID right);
  void EndIf();

 private:
  /// One slot's definitions: each component's current value and which components have one.
  struct SlotState {
    ValueID components[4] = {INVALID_VALUE_ID, INVALID_VALUE_ID, INVALID_VALUE_ID,
                             INVALID_VALUE_ID};
    uint8_t assignedMask = 0;
  };

  struct Slot {
    SLType type = SLType::Void;
    uint8_t width = 1;
    SlotState state = {};
    std::string debugName = {};
    /// The stage's node count when the slot was created. A slot created inside a branch or a loop
    /// lives and dies with that body, so it needs no value on the path that skips it.
    uint32_t createdAt = 0;
  };

  /// One open branch: the node that opens it, the slot states it entered with, the value each slot
  /// spelled when it entered, and the slots it changed.
  struct OpenIf {
    uint32_t beginNode = 0;
    std::vector<SlotState> saved = {};
    std::vector<ValueID> savedValues = {};
    std::vector<uint8_t> dirty = {};
  };

  /// One open loop: the node that opens it, the slot states it entered with, the slots it changed,
  /// the slots that became loop arguments with their initial definitions and text variables, and
  /// the break nodes it collected.
  struct OpenLoop {
    uint32_t beginNode = 0;
    std::vector<SlotState> saved = {};
    std::vector<uint8_t> dirty = {};
    std::vector<SlotID> argSlots = {};
    std::vector<ValueID> argInitials = {};
    std::vector<uint32_t> argTemps = {};
    std::vector<uint32_t> breakNodes = {};
  };

  /// The single value a slot state spells: the one value every component shares, or a construct of
  /// the components that differ.
  ValueID ValueOf(const SlotState& state, SLType type, uint8_t width);

  /// A loop step must be a positive int constant: the header test is the loop's only exit, so a
  /// zero or negative step would never terminate and a uniform step cannot be proven at all.
  bool CheckLoopStep(ValueID step, std::string* error) const;

  /// Marks the slot as changed inside every open region.
  void NoteAssigned(SlotID slot);

  ProgramIRState* state = nullptr;
  ProgramIRValues* values = nullptr;
  std::vector<Slot> slots = {};
  std::vector<OpenIf> openIfs = {};
  std::vector<OpenLoop> openLoops = {};
};

}  // namespace tgfx
