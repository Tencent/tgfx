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
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <vector>
#include "gpu/ir/ProgramIRState.h"

namespace tgfx {

/// The node emission core and the pure expression creators of one program. Every creator and the
/// control flow append through this class, so the operand checks, the region facts and the stage's
/// kind lists are recorded in one place. A value is defined once, by the node this class returns,
/// and a later change to anything the expression read cannot reach it.
class ProgramIRValues {
 public:
  explicit ProgramIRValues(ProgramIRState* state);

  // ── Node emission, shared with the control flow ─────────────────────────────────────────────

  /// Appends one value node to the current stage and returns the value it defines.
  ValueID AddValueNode(IRNodeKind kind, SLType type, const std::vector<ValueID>& operands,
                       uint32_t aux, Precision precision, std::string debugName = {});
  ValueID AddValueNode(IRNodeKind kind, SLType type, std::initializer_list<ValueID> operands,
                       uint32_t aux, Precision precision, std::string debugName = {});
  ValueID AddValueNode(IRNodeKind kind, SLType type, const ValueID* operands, size_t count,
                       uint32_t aux, Precision precision, std::string debugName = {});

  /// Append the fixed operands and variable region state directly to the stage pool.
  uint32_t AddEffectNode(IRNodeKind kind, std::initializer_list<ValueID> operands, uint32_t aux,
                         const std::vector<ValueID>& regionValues = {});
  uint32_t AddConditionNode(IRNodeKind kind, IRConditionOp op, ValueID left, ValueID right,
                            const std::vector<ValueID>& regionValues = {});

  /// Appends operands to the current stage's pool and returns their offset.
  uint32_t AppendOperands(const ValueID* operands, size_t count);

  /// Whether the value may be read where the build currently stands: it exists, it belongs to this
  /// stage or to the interface both stages share, and the branch or loop that defined it is still
  /// open.
  bool CheckOperand(ValueID id, const char* what);

  /// Whether the value's type matches the expected one.
  bool CheckType(ValueID id, SLType expected, const char* what);

  /// Whether the operands make a valid test where the build currently stands.
  bool CheckConditionTest(IRConditionOp op, ValueID left, ValueID right, const char* what);

  /// Counts one more spelling of a value the text prints. An id the value table does not carry is
  /// skipped: a build that already failed may hand one over, and the count must never reach past
  /// the table.
  void NoteUse(ValueID id);

  // ── Pure nodes ──────────────────────────────────────────────────────────────────────────────

  /// Creates a float constant. The bits are kept exactly, so no backend loses precision before it
  /// formats them.
  ValueID CreateConstant(float value, Precision precision);
  /// Creates an int constant (the loop counters and index math need them).
  ValueID CreateIntConstant(int32_t value);
  /// Creates a component selection whose mask is parsed from a spelling such as "xy" or "rgba".
  ValueID CreateSwizzle(ValueID source, std::string swizzle, std::string debugName);
  /// Creates a component selection from an already parsed mask.
  ValueID CreateSwizzle(ValueID source, const SwizzleMask& mask, std::string debugName);
  /// Creates a vector or matrix whose target type is the caller's intent.
  ValueID CreateConstruct(SLType type, const std::vector<ValueID>& args);
  /// Creates a binary operation.
  ValueID CreateBinary(IRBinaryOp op, ValueID left, ValueID right, std::string debugName);
  /// Creates an operator call.
  ValueID CreateCall(OperatorID op, NodeOperands args, std::string debugName);
  /// Creates a builtin read.
  ValueID CreateBuiltin(IRBuiltin builtin);
  /// Creates a texture read.
  ValueID CreateTextureSample(ValueID sampler, ValueID coordinate, std::string debugName);
  /// Creates one element of a uniform array.
  ValueID Index(ValueID array, ValueID index);
  /// Converts between int and float.
  ValueID CreateConvert(ValueID source, SLType target);
  /// Creates the framebuffer color the fragment stage fetches.
  ValueID ReadDestinationColor();

 private:
  /// Marks the varying an operand reads, so the declaration knows whether a stage ever writes it.
  void NoteRead(ValueID id);

  /// Records what the stage learns from one appended node: which values the text spells, whether
  /// the result depends on a region, and the node's membership in the stage's kind lists.
  void NoteFacts(StageIR& stage, uint32_t nodeIndex, const ValueID* operands, size_t count);

  /// Whether the region a cached constant belongs to is still open where the build stands.
  bool ConstantScopeIsOpen(uint32_t scope) const;

  ProgramIRState* state = nullptr;
  struct ConstantEntry {
    ValueID id = INVALID_VALUE_ID;
    /// The region the value was created in; NO_SCOPE outside every branch and loop.
    uint32_t scope = NO_SCOPE;
  };
  /// The constant of each (kind, precision, bits) with the region it belongs to: a repeated
  /// literal is one value only while that region is still open.
  std::unordered_map<uint64_t, ConstantEntry> constants = {};
};

}  // namespace tgfx
