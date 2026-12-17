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

#pragma once

#include <string>
#include <vector>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

template <typename Tag>
class Value;

/// The builder of a single-assignment program. Every value is defined once, by an interface
/// declaration or by one node of its stage's list, and the builder is the only place that decides
/// where a value is defined.
///
/// The emitter-facing surface has three groups. Interface declarations name a resource the stage
/// declares. Pure node creators return the value one expression produces; the expression is
/// evaluated exactly once, at its definition, and a later change to anything it read cannot reach
/// it. Slots stand for the mutable variables a processor wants: a slot carries the current
/// definition of each component, and a read returns that definition, so a processor writes
/// `assign` and `read` while the program stays single-assignment.
///
/// A branch or a loop that changes a slot closes with one merge value per changed slot, carrying
/// what the slot holds on the path that skipped the body and on the path that ran it. A slot with
/// no definition on one of the two paths fails the build.
class ProgramIRBuilder {
 public:
  using SlotID = uint32_t;

  ProgramIRBuilder() = default;
  // ForScope, IfScope and the typed Value handles hold a pointer to this builder, so a copied or
  // moved builder would leave them aimed at the old object.
  ProgramIRBuilder(const ProgramIRBuilder&) = delete;
  ProgramIRBuilder& operator=(const ProgramIRBuilder&) = delete;

  // ── Interface declarations ──────────────────────────────────────────────────────────────────

  /// Declares one vertex attribute and returns the value that reads it. A repeat declaration under
  /// the same name returns the existing value, and a different type fails the build.
  /// @param attribute The declaration; its location and value are assigned by the builder.
  ValueID AddAttribute(AttributeIR attribute);

  /// Declares one varying and returns the value both stages share. A repeat declaration under the
  /// same name returns the existing value, and a different type fails the build.
  /// @param varying The declaration; its location, value and stored flag are assigned by the
  ///                builder.
  ValueID AddVarying(VaryingIR varying);

  /// Declares one uniform block member and returns the value that reads it. A repeat declaration
  /// under the same name returns the existing value when the stage, type and count agree, and
  /// fails the build when they do not.
  /// @param uniform The declaration; its binding, offsets, size and value are assigned by the
  ///                builder.
  ValueID AddUniform(UniformIR uniform);

  /// Sets the processor context AddOpUniform registers under: the owner index and the name suffix
  /// the program assigns. ProgramBuilder's scope stack calls this again with the processor on top
  /// whenever a scope enters or leaves, so the context never names a processor that already left.
  /// @param ownerIndex The processor's index, or NO_UNIFORM_OWNER for a program-level uniform.
  /// @param suffix     The mangled suffix the uniform's name gains.
  void EnterProcessor(uint32_t ownerIndex, std::string suffix);

  /// Declares one uniform under the current processor context: the base name gains the context's
  /// suffix and owner, so the names and offsets match a hand-registered uniform.
  /// @param baseName The name without the processor suffix.
  /// @param type     The member's type.
  /// @param stage    The stage whose block the member joins.
  /// @param count    The element count; one declares a single member.
  ValueID AddOpUniform(const std::string& baseName, SLType type, ShaderStage stage,
                       uint32_t count = 1);

  /// Declares one sampler and returns the value that reads it. A repeat declaration under the same
  /// name returns the existing value, and a different type fails the build.
  /// @param sampler The declaration; its binding and value are assigned by the builder.
  ValueID AddSampler(SamplerIR sampler);

  const InterfaceIR& Interface() const {
    return ir.interface;
  }

  /// The value the interface declared for this attribute name, or INVALID_VALUE_ID. Resolution
  /// goes through the declaration table, so a printed name can never mint a value.
  ValueID FindAttribute(const std::string& name) const;

  /// The value the interface declared for this uniform name, or INVALID_VALUE_ID.
  ValueID FindUniform(const std::string& name) const;

  // ── Pure nodes ──────────────────────────────────────────────────────────────────────────────

  /// Creates a float constant. The bits are kept exactly, so no backend loses precision before it
  /// formats them.
  /// @param value     The constant.
  /// @param precision The precision the constant is declared under.
  ValueID CreateConstant(float value, Precision precision = Precision::High);

  /// Creates an int constant (the loop counters and index math need them).
  /// @param value The constant.
  ValueID CreateIntConstant(int32_t value);

  /// Creates a component selection whose mask is parsed from a spelling such as "xy" or "rgba".
  /// @param source    The value the selection reads.
  /// @param swizzle   The spelling; it must select one to four known components.
  /// @param debugName The printing hint, when the result should carry one.
  ValueID CreateSwizzle(ValueID source, std::string swizzle, std::string debugName = {});

  /// Creates a component selection from an already parsed mask. A typed selection builds its mask
  /// at compile time, so this form never re-parses a spelling.
  /// @param source    The value the selection reads.
  /// @param mask      The components to select; a component the source lacks fails the build.
  /// @param debugName The printing hint, when the result should carry one.
  ValueID CreateSwizzle(ValueID source, const SwizzleMask& mask, std::string debugName = {});

  /// Creates a vector or matrix whose target type is the caller's intent; the operand widths must
  /// supply exactly that many components.
  /// @param type The result type.
  /// @param args The operands, in component order.
  ValueID CreateConstruct(SLType type, const std::vector<ValueID>& args);

  /// Creates a binary operation. The result type follows the operator and both operands; a pair
  /// the type rules reject leaves no node and records the reason.
  /// @param op        The operator.
  /// @param left      The left operand.
  /// @param right     The right operand.
  /// @param debugName The printing hint, when the result should carry one.
  ValueID CreateBinary(IRBinaryOp op, ValueID left, ValueID right, std::string debugName = {});

  /// Creates an operator call. The result type comes from the operator manifest, which also
  /// rejects a wrong argument count or type at the call site.
  /// @param op        The operator to invoke.
  /// @param args      The arguments, in declaration order.
  /// @param debugName The printing hint, when the result should carry one.
  ValueID CreateCall(OperatorID op, const std::vector<ValueID>& args, std::string debugName = {});

  /// Creates a builtin read. The type and the stage come from the builtin itself.
  /// @param builtin The builtin to read.
  ValueID CreateBuiltin(IRBuiltin builtin);

  /// Creates a texture read. The sampler type comes from the sampler value, and the coordinate
  /// must be a float2. A channel selection belongs in a swizzle node over the result.
  /// @param sampler   The sampler value.
  /// @param coordinate The float2 coordinate.
  /// @param debugName The printing hint, when the result should carry one.
  ValueID CreateTextureSample(ValueID sampler, ValueID coordinate, std::string debugName = {});

  /// Creates one element of a uniform array: the element type comes from the declaration and the
  /// index is a value, so a loop counter can address an element.
  /// @param array The uniform array value.
  /// @param index The int index; a constant outside the array fails the build.
  ValueID Index(ValueID array, ValueID index);

  /// Converts between int and float. The target picks the direction; a source already of the
  /// target type returns unchanged.
  /// @param source The value to convert.
  /// @param target The type to convert to.
  ValueID CreateConvert(ValueID source, SLType target);

  /// Creates the framebuffer color the fragment stage fetches. The read carries no operand, so
  /// every call adds one node and the printer spells all of them as the same builtin.
  ValueID ReadDestinationColor();

  // ── Slots ───────────────────────────────────────────────────────────────────────────────────

  /// Creates a slot of the given type: the single-assignment stand-in for a mutable variable.
  /// @param type      The slot's type; a sampler has no storage and is refused.
  /// @param debugName The printing hint the slot's values carry.
  SlotID CreateSlot(SLType type, std::string debugName = {});

  /// Returns the slot's current definition. A component with no definition fails the build and
  /// names the slot and the component.
  /// @param slot The slot to read.
  ValueID ReadSlot(SlotID slot);

  /// Defines the whole slot as the given value.
  /// @param slot  The slot to write.
  /// @param value The value every component takes.
  void AssignSlot(SlotID slot, ValueID value);

  /// Defines the selected components of the slot. The other components keep their definitions, and
  /// a component with none fails the build when the slot is read.
  /// @param slot  The slot to write.
  /// @param mask  The components to write; they must be distinct and within the slot's width.
  /// @param value The value the selected components take.
  void AssignSlotComponent(SlotID slot, const SwizzleMask& mask, ValueID value);

  // ── Effects ─────────────────────────────────────────────────────────────────────────────────

  /// Stores the fragment stage's color output, with the render target's write swizzle applied.
  /// @param src The color to store.
  void StoreColorOutput(ValueID src);

  /// Stores the clip-space position the vertex stage writes.
  /// @param src The position to store.
  void StorePosition(ValueID src);

  /// Stores a value into a varying. Only the vertex stage may write one.
  /// @param varying The varying to write.
  /// @param src     The value it takes.
  void StoreVarying(ValueID varying, ValueID src);

  /// Kills the fragment when the premultiplied source is fully transparent.
  /// @param condition A three or four component float value.
  void CreateDiscard(ValueID condition);

  /// Kills the fragment when the scalar test reads greater than zero.
  /// @param condition The float value the test reads.
  void CreateDiscardWhen(ValueID condition);

  /// Kills the fragment when the test holds.
  /// @param op    The test.
  /// @param left  The left operand.
  /// @param right The right operand; a greater-than-zero test takes none.
  void CreateDiscardWhen(IRConditionOp op, ValueID left, ValueID right);

  /// Leaves the innermost open loop when the scalar test reads greater than zero.
  /// @param condition The float value the test reads.
  void CreateBreakWhen(ValueID condition);

  /// Leaves the innermost open loop when the test holds.
  /// @param op    The test.
  /// @param left  The left operand.
  /// @param right The right operand; a greater-than-zero test takes none.
  void CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right);

  // ── Control ─────────────────────────────────────────────────────────────────────────────────

  /// Opens a for loop whose end is bound to the scope: an early return between the calls cannot
  /// leave an unmatched loop in the node list. ForScope is the only way to open one.
  class ForScope {
   public:
    /// @param builder     The builder that records the loop.
    /// @param init        The counter's initial value.
    /// @param bound       The counter's inclusive bound.
    /// @param step        The counter's step; a positive int constant, so termination is provable.
    /// @param counterName The printing hint of the counter.
    ForScope(ProgramIRBuilder* builder, ValueID init, ValueID bound, ValueID step,
             const std::string& counterName);
    ~ForScope();
    ForScope(const ForScope&) = delete;
    ForScope& operator=(const ForScope&) = delete;

    /// The counter the body reads, or INVALID_VALUE_ID when the loop could not be opened.
    ValueID counter() const {
      return counterValue;
    }

   private:
    ProgramIRBuilder* builder = nullptr;
    ValueID counterValue = INVALID_VALUE_ID;
  };

  /// Opens a branch whose end is bound to the scope, the way ForScope binds a loop. The body is
  /// the nodes created before the scope ends; they run when the test holds and are skipped
  /// otherwise. IfScope is the only way to open a branch.
  class IfScope {
   public:
    /// @param builder The builder that records the branch.
    /// @param op      The test.
    /// @param left    The left operand.
    /// @param right   The right operand; a greater-than-zero test takes none.
    IfScope(ProgramIRBuilder* builder, IRConditionOp op, ValueID left, ValueID right);
    ~IfScope();
    IfScope(const IfScope&) = delete;
    IfScope& operator=(const IfScope&) = delete;

    /// Whether the branch opened. It stays false when the builder had already failed or the two
    /// operands do not make a valid test, and a scope that did not open closes nothing.
    bool opened() const {
      return isOpen;
    }

   private:
    ProgramIRBuilder* builder = nullptr;
    bool isOpen = false;
  };

  /// Moves the emission to the named stage. A stage cannot change inside a branch or a loop.
  /// @param stage The stage every later node belongs to.
  void SetStage(ShaderStage stage);

  /// Sets the render target's write swizzle ("aaaa" for an alpha-only target). StoreColorOutput
  /// applies it, so the channel the target keeps receives the right component.
  /// @param swizzle The component spelling the output takes.
  void SetOutputSwizzle(std::string swizzle);

  /// A counter for the temporary names the emitters mint (clamped coordinates).
  uint32_t NextCoordIndex() {
    return nextCoordIndex++;
  }

  const ProgramIR& IR() const {
    return ir;
  }

  /// Records that an emitter stopped because a value it needs is missing. Without this the draw
  /// quietly loses the processor, and only a much later contract check could notice.
  /// @param what The name of the missing input.
  void ReportMissing(const char* what);

  /// Records why the program cannot be built. The first error wins: a later stage of the same
  /// emission usually reports a symptom of the same cause, and overwriting it loses the origin.
  /// @param error The reason.
  void MarkFailed(std::string error) {
    if (failure.empty()) {
      // The processor on top of the stack names the emission the failure came from; a failure
      // outside every processor scope keeps the bare reason.
      failure = processorSuffix.empty() ? std::move(error) : processorSuffix + ": " + error;
    }
  }

  bool Failed() const {
    return !failure.empty();
  }

  const std::string& Failure() const {
    return failure;
  }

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

  ValueID BeginForLoop(ValueID init, ValueID bound, ValueID step, const std::string& counterName);
  void EndForLoop();
  bool BeginIf(IRConditionOp op, ValueID left, ValueID right);
  void EndIf();

  /// Appends one value node to the current stage and returns the value it defines.
  ValueID AddValueNode(IRNodeKind kind, SLType type, const std::vector<ValueID>& operands,
                       uint32_t aux, Precision precision, std::string debugName);

  /// Appends one node that produces no value.
  uint32_t AddEffectNode(IRNodeKind kind, const std::vector<ValueID>& operands, uint32_t aux);

  /// Appends operands to the current stage's pool and returns their offset.
  uint32_t AppendOperands(const std::vector<ValueID>& operands);
  /// The same for a fixed operand list a creator keeps on its stack: no vector is built.
  uint32_t AppendOperands(const ValueID* operands, size_t count);
  ValueID AddValueNode(IRNodeKind kind, SLType type, const ValueID* operands, size_t count,
                       uint32_t aux, Precision precision, std::string debugName = {});
  ValueID AddValueNode(IRNodeKind kind, SLType type, std::initializer_list<ValueID> operands,
                       uint32_t aux, Precision precision, std::string debugName = {});
  uint32_t AddEffectNode(IRNodeKind kind, const ValueID* operands, size_t count, uint32_t aux);
  uint32_t AddEffectNode(IRNodeKind kind, std::initializer_list<ValueID> operands, uint32_t aux);

  /// Whether the value may be read where the builder currently stands: it exists, it belongs to
  /// this stage or to the interface both stages share, and the branch or loop that defined it is
  /// still open.
  bool CheckOperand(ValueID id, const char* what);

  /// Whether the operands make a valid test where the builder stands.
  bool CheckConditionTest(IRConditionOp op, ValueID left, ValueID right, const char* what);

  /// Whether the value's type matches the expected one.
  bool CheckType(ValueID id, SLType expected, const char* what);

  /// The single value a slot state spells: the one value every component shares, or a construct of
  /// the components that differ.
  ValueID ValueOf(const SlotState& state, SLType type, uint8_t width);

  /// The value's debug name in quotes, or its id when it carries none: the subject of an error.
  std::string DescribeValue(ValueID id) const;

  /// The innermost open branch or loop as the index of the node that opens it, or NO_SCOPE.
  uint32_t CurrentScope() const;

  /// A loop step must be a positive int constant: the header test is the loop's only exit, so a
  /// zero or negative step would never terminate and a uniform step cannot be proven at all.
  bool CheckLoopStep(ValueID step, std::string* error) const;

  const UniformIR* FindUniformByValue(ValueID id) const;

  UniformBlockIR& EnsureUniformBlock(ShaderStage stage, uint32_t binding);

  /// Marks the varying an operand reads, so the declaration knows whether a stage ever writes it.
  void NoteRead(ValueID id);

  /// Records what the stage learns from one appended node: which values the text spells, whether
  /// the result depends on a region, and the node's membership in the stage's kind lists.
  void NoteFacts(StageIR& stage, uint32_t nodeIndex, const ValueID* operands, size_t count);

  /// The interface declarations by name, so a repeat declaration and a lookup never scan.
  std::unordered_map<std::string, ValueID> attributesByName = {};
  std::unordered_map<std::string, ValueID> varyingsByName = {};
  std::unordered_map<std::string, ValueID> uniformsByName = {};
  std::unordered_map<std::string, ValueID> samplersByName = {};
  /// The constant of each (kind, precision, bits): a repeated literal is one value.
  std::unordered_map<uint64_t, ValueID> constants = {};

  ProgramIR ir = {};
  std::string failure = {};
  ShaderStage currentStage = ShaderStage::Fragment;
  std::string outputSwizzle = {};
  std::vector<Slot> slots = {};
  std::vector<OpenIf> openIfs = {};
  std::vector<OpenLoop> openLoops = {};
  std::vector<uint32_t> openRegions = {};
  uint32_t nextTemp = 0;
  uint32_t processorOwner = NO_UNIFORM_OWNER;
  std::string processorSuffix = {};
  uint32_t nextAttributeLocation = 0;
  uint32_t nextVaryingLocation = 0;
  uint32_t nextSamplerBinding = 0;
  uint32_t vertexUniformCursor = 0;
  uint32_t fragmentUniformCursor = 0;
  uint32_t nextCoordIndex = 0;
};

}  // namespace tgfx
