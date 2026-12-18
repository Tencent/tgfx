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

#include <string>
#include <vector>
#include "gpu/ir/ProgramIR.h"
#include "gpu/ir/ProgramIRControl.h"
#include "gpu/ir/ProgramIRDeclarations.h"
#include "gpu/ir/ProgramIRState.h"
#include "gpu/ir/ProgramIRValues.h"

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
///
/// The work is split across three collaborators this class owns: ProgramIRDeclarations holds the
/// interface tables and the uniform layout, ProgramIRValues holds the node tables and the pure
/// expressions, and ProgramIRControl holds the slots, the regions and the effect nodes. This class
/// is the one owner of their shared state and the facade every caller reaches them through.
class ProgramIRBuilder {
 public:
  using SlotID = uint32_t;

  ProgramIRBuilder();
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

  /// Names the stage's uniform block; see ProgramIRDeclarations::NameUniformBlock.
  /// @param stage The stage the block belongs to.
  /// @param name  The name the shader declared.
  void NameUniformBlock(ShaderStage stage, const std::string& name);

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
    return state.ir.interface;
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
  /// Creates a boolean literal.
  ValueID CreateBoolConstant(bool value);
  /// Creates an unsigned literal.
  ValueID CreateUintConstant(uint32_t value);
  /// Creates one comparison of two values of one type; the type rules reject operands that do not
  /// compare and record the reason.
  ValueID CreateCompare(IRCompareOp op, ValueID left, ValueID right);
  /// Creates one boolean connective over one or two operands.
  ValueID CreateLogical(IRLogicalOp op, const std::vector<ValueID>& args);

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

  /// Creates one math operation over one or two operands. The type rules reject an operand count
  /// or a type the form does not take and record the reason.
  /// @param op        The math form.
  /// @param args      The operands, in order.
  /// @param debugName The printing hint, when the result should carry one.
  /// Creates one derivative of a float value; only the fragment stage computes it.
  ValueID CreateDerivative(IRDerivativeOp op, ValueID operand);

  ValueID CreateMath(IRMathOp op, const std::vector<ValueID>& args, std::string debugName = {});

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
  /// Creates one texture read with an explicit level (textureLod).
  ValueID CreateTextureSampleLod(ValueID sampler, ValueID coordinate, ValueID level,
                                 std::string debugName = {});
  /// Creates one texel read (texelFetch).
  ValueID CreateTextureFetch(ValueID sampler, ValueID coordinate, ValueID level,
                             std::string debugName = {});
  /// Creates one texture size query (textureSize).
  ValueID CreateTextureSize(ValueID sampler, ValueID level, std::string debugName = {});
  /// Creates one texture read with an explicit gradient (textureGrad).
  ValueID CreateTextureSampleGrad(ValueID sampler, ValueID coordinate, ValueID dPdx, ValueID dPdy,
                                  std::string debugName = {});

  /// Creates one element of a uniform array: the element type comes from the declaration and the
  /// index is a value, so a loop counter can address an element.
  /// @param array The uniform array value.
  /// @param index The int index; a constant outside the array fails the build.
  ValueID Index(ValueID array, ValueID index);

  /// Reads one column of a matrix value by a constant index; see ProgramIRValues::MatrixColumn.
  ValueID MatrixColumn(ValueID matrix, ValueID index);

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
    return state.nextCoordIndex++;
  }

  const ProgramIR& IR() const {
    return state.ir;
  }

  /// Records that an emitter stopped because a value it needs is missing. Without this the draw
  /// quietly loses the processor, and only a much later contract check could notice.
  /// @param what The name of the missing input.
  void ReportMissing(const char* what);

  /// Records why the program cannot be built. The first error wins: a later stage of the same
  /// emission usually reports a symptom of the same cause, and overwriting it loses the origin.
  /// @param error The reason.
  void MarkFailed(std::string error) {
    state.Fail(std::move(error));
  }

  bool Failed() const {
    return state.Failed();
  }

  const std::string& Failure() const {
    return state.failure;
  }

 private:
  /// The one owner of the state the collaborators share, declared before them so they can take
  /// its address.
  ProgramIRState state = {};
  ProgramIRDeclarations declarations;
  ProgramIRValues values;
  ProgramIRControl control;
};

}  // namespace tgfx
