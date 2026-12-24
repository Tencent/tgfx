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

#include <initializer_list>
#include <string>
#include <vector>
#include "gpu/ir/ProgramIR.h"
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
/// A region publishes only explicitly returned values to its enclosing scope.
class ProgramIRBuilder {
 public:
  ProgramIRBuilder();
  // Regions and the typed Value handles hold a pointer to this builder, so a copied or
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
  void EnterProcessor(uint32_t ownerIndex);

  std::string MangleName(const std::string& name) const {
    return name + state.processorSuffix;
  }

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
  ValueID CreateCall(OperatorID op, std::initializer_list<ValueID> args,
                     std::string debugName = {});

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

  /// A loop or branch carries exactly its explicit inputs. Finish while its values are in scope.
  class Region {
   public:
    Region(ProgramIRBuilder* owner, ValueID init, ValueID bound, ValueID step,
           const std::string& name, std::vector<ValueID> inputs = {});
    Region(ProgramIRBuilder* owner, IRConditionOp op, ValueID left, ValueID right,
           std::vector<ValueID> inputs = {});
    ~Region();
    Region(const Region&) = delete;
    Region& operator=(const Region&) = delete;
    bool opened() const {
      return begin != INVALID_NODE;
    }
    ValueID counter() const {
      return counterValue;
    }
    ValueID argument(size_t k) const;
    std::vector<ValueID> finish(const std::vector<ValueID>& outputs);

   private:
    friend class ProgramIRBuilder;
    bool checkInputs();
    bool checkOutputs(const std::vector<ValueID>& outputs);
    ProgramIRBuilder* builder = nullptr;
    Region* outer = nullptr;
    std::vector<ValueID> initial = {};
    uint32_t begin = INVALID_NODE;
    ValueID counterValue = INVALID_VALUE_ID;
  };
  void CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right,
                       const std::vector<ValueID>& exit = {});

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
  bool CheckLoopStep(ValueID step, std::string* error) const;
  Region* currentLoop = nullptr;
};

}  // namespace tgfx
