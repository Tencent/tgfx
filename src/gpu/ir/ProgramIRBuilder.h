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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <unordered_map>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// Linear SSA builder for the backend-neutral program IR. Every expression creates its result
/// value; callers cannot mutate an existing value's type or defining expression.
template <typename Tag>
class Value;

class ProgramIRBuilder {
 public:
  ProgramIRBuilder() = default;
  // ForScope and the typed Value handles hold a pointer to this builder, so a copied or moved
  // builder would leave them aimed at the old object.
  ProgramIRBuilder(const ProgramIRBuilder&) = delete;
  ProgramIRBuilder& operator=(const ProgramIRBuilder&) = delete;

  ValueID CreateValue(SLType type, Precision precision, IRValueKind kind,
                      std::string debugName = {});

  /// Returns the existing value for a name, or creates one. Resource and local names are unique
  /// after processor mangling, so this keeps the interface and the dual-write path on one ID.
  ValueID InternValue(const std::string& name, SLType type, Precision precision, IRValueKind kind);

  /// The counters for the temporary names the emitters mint (texture reads, clamped coordinates).
  /// The IR owns the name space, so they live here instead of on a text builder.
  uint32_t NextCoordIndex() {
    return nextCoordIndex++;
  }

  ValueID AddAttribute(AttributeIR attribute);

  ValueID AddVarying(VaryingIR varying);

  ValueID AddUniform(UniformIR uniform);

  /// Sets the processor context AddOpUniform registers under: the owner index and the name
  /// suffix the program assigns. ProgramBuilder's guard pairs every Enter with a Leave.
  void EnterProcessor(uint32_t ownerIndex, std::string suffix);

  void LeaveProcessor();

  /// Declares one operator uniform under the current processor context: the base name gains the
  /// context's suffix and owner, so the names and offsets match a hand-registered uniform.
  /// A repeat registration returns the existing value, so EnsureUniforms and Emit compose.
  ValueID AddOpUniform(const std::string& baseName, SLType type, ShaderStage stage,
                       uint32_t count = 1);

  ValueID AddSampler(SamplerIR sampler);

  const InterfaceIR& Interface() const {
    return ir.interface;
  }

  ValueID CreateConstant(float value, Precision precision = Precision::High);

  /// Creates an int constant (the loop counters and index math need them).
  ValueID CreateIntConstant(int32_t value);

  /// Creates a component selection. The result type follows the source width and the mask, so a
  /// mask the source cannot cover fails here instead of printing an expression that never compiles.
  ValueID CreateSwizzle(ValueID source, std::string swizzle, std::string debugName = {});

  /// Creates a component selection from an already parsed mask. A typed selection builds its mask
  /// at compile time, so this form never re-parses a spelling.
  ValueID CreateSwizzle(ValueID source, const SwizzleMask& mask, std::string debugName = {});

  /// Creates a vector or matrix whose target type is the caller's intent; the operand widths must
  /// supply exactly that many components.
  ValueID CreateConstruct(SLType type, const std::vector<ValueID>& args);

  /// Creates a binary operation. The result type follows the operator and both operands; a pair
  /// the type rules reject leaves no node and records the reason.
  ValueID CreateBinary(IRBinaryOp op, ValueID left, ValueID right, std::string debugName = {});

  /// Creates an operator call. The result type comes from the operator manifest, which also
  /// rejects a wrong argument count or type at the call site instead of at validation time.
  ValueID CreateCall(OperatorID op, const std::vector<ValueID>& args, std::string debugName = {});

  /// Creates a builtin read. The type and the stage come from the builtin itself.
  ValueID CreateBuiltin(IRBuiltin builtin);

  /// Creates a texture read. The sampler type comes from the sampler value, and the coordinate
  /// must be a float2. A channel selection belongs in a swizzle expression over the result.
  ValueID CreateTextureSample(ValueID sampler, ValueID coordinate, std::string debugName = {});

  /// One element of a uniform array: the element type comes from the declaration and the index is
  /// a value, so a loop counter can address an element.
  ValueID Index(ValueID array, ValueID index);

  /// The value the interface declared for this attribute name, or INVALID_VALUE_ID. Resolution
  /// goes through the declaration table, so a printed name can never mint a value.
  ValueID FindAttribute(const std::string& name) const;

  /// The value the interface declared for this uniform name, or INVALID_VALUE_ID.
  ValueID FindUniform(const std::string& name) const;

  void SetStage(ShaderStage stage);

  /// The render target's write swizzle ("aaaa" for an alpha-only target). StoreOutput applies it
  /// to the color output, so the channel the target keeps receives the right component.
  void SetOutputSwizzle(std::string swizzle);

  /// Writes a local value. The destination must not carry a stage-output role; a stage output is
  /// written through StoreOutput so the output swizzle and the framebuffer target apply.
  void Assign(LValue dst, ValueID src);

  /// Opens a for loop whose end is bound to the scope: an early return between the calls cannot
  /// leave an unmatched loop in the statement stream. ForScope is the only way to open one, so the
  /// statement stream can never carry an unmatched begin.
  class ForScope {
   public:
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
  /// the statements pushed before the scope ends; they run when the test holds and are skipped
  /// otherwise. IfScope is the only way to open a branch, so the statement stream can never carry
  /// an unmatched begin.
  class IfScope {
   public:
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

  /// Converts between int and float (the IR is strongly typed). The target picks the
  /// direction; a source already of the target type returns unchanged.
  ValueID CreateConvert(ValueID source, SLType target);

  /// Writes a value. The destination's role decides where it lands: FragmentOutput becomes the
  /// framebuffer color (with the output swizzle applied), VertexPosition the clip-space position,
  /// and any other value an ordinary local store.
  void StoreOutput(ValueID dst, ValueID src);

  /// Stores a typed value into the output slot: the processor tail's common form, so a typed
  /// operator result needs no id extraction at the call site.
  template <typename Tag>
  void StoreOutput(ValueID dst, const Value<Tag>& src);

  /// Marks the structural role a value plays in its stage (see IRStageRole). The emitters call
  /// this right after creating the value; the backends' semantic decisions read the role
  /// instead of matching the value's printed name.
  void MarkStageRole(ValueID value, IRStageRole role);

  void CreateDiscard(ValueID condition);

  /// Kills the fragment when the scalar test reads greater than zero.
  void CreateDiscardWhen(ValueID condition);

  /// Kills the fragment when the test holds. A two-operand test compares left with right, which
  /// must be visible here and share one numeric type.
  void CreateDiscardWhen(IRConditionOp op, ValueID left, ValueID right);

  /// Leaves the innermost open loop when the scalar test reads greater than zero. A break outside
  /// every loop fails the build, since no loop can resume after it.
  void CreateBreakWhen(ValueID condition);

  /// Leaves the innermost open loop when the test holds. A two-operand test compares left with
  /// right, which must be visible here and share one numeric type.
  void CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right);

  void StoreVarying(LValue dst, ValueID src);

  const ProgramIR& IR() const {
    return ir;
  }

  /// Records that an emitter stopped because a value it needs is missing. Without this the draw
  /// quietly loses the processor, and only a much later contract check could notice.
  void ReportMissing(const char* what);

  /// Records why the program cannot be built. The first error wins: a later stage of the same
  /// emission usually reports a symptom of the same cause, and overwriting it loses the origin.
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
  /// Begins a runtime for loop: the statements pushed until the matching EndForLoop form the
  /// loop body. Returns the counter, an int local scoped to the body and named counterName; the
  /// loop runs while counter <= bound, stepping by step. ForScope is the only caller.
  ValueID BeginForLoop(ValueID init, ValueID bound, ValueID step, const std::string& counterName);

  /// Closes the innermost open BeginForLoop. ForScope is the only caller.
  void EndForLoop();

  /// Begins a branch whose body is the statements pushed until the matching EndIf. The operands
  /// must be visible where the branch opens and are read once, as the branch opens. Returns false
  /// and fails the builder when the test is not valid. IfScope is the only caller.
  bool BeginIf(IRConditionOp op, ValueID left, ValueID right);

  /// Closes the innermost open BeginIf. IfScope is the only caller.
  void EndIf();

  ValueID AddExpr(IRExpr expr, const std::string& debugName = {});

  /// Fixes an effectful expression's evaluation at the point it was created: one statement reads
  /// it into a local, so every later reference reads that local instead of re-evaluating the node
  /// at its first consumer. The local is nameless unless a name is given, which an emitter passes
  /// when the shader should spell the value under a name of its own. Pure expressions never go
  /// through here.
  ValueID Anchor(ValueID expression, const std::string& name = {});

  /// The uniform declaration that owns the value, or null when the value is not a uniform.
  const UniformIR* FindUniformByValue(ValueID id) const;

  /// Whether the value can be read where the builder currently stands: it exists, and either it
  /// carries no storage or the loop that owns it is still open.
  bool CheckVisible(ValueID id, const char* what);

  /// Whether the operands make a valid test where the builder stands: a greater-than-zero test
  /// reads one float and carries no second operand, and every other test reads two visible values
  /// of one numeric type. Reports the reason and returns false when they do not.
  bool CheckConditionTest(IRConditionOp op, ValueID left, ValueID right, const char* what);

  /// A loop step must be a positive int constant: the header test is the loop's only exit, so a
  /// zero or negative step would never terminate and a uniform step cannot be proven at all.
  bool CheckLoopStep(ValueID step, std::string* error) const;

  /// Whether the value is the counter of any loop that is still open in this stage.
  bool WritesLoopCounter(ValueID value) const;

  uint32_t CurrentScope() const;

  UniformBlockIR& EnsureUniformBlock(ShaderStage stage, uint32_t binding);

  ProgramIR ir = {};
  std::string failure = {};
  ShaderStage currentStage = ShaderStage::Fragment;
  std::string outputSwizzle = {};
  std::unordered_map<std::string, ValueID> valuesByName = {};
  /// One open block, innermost last: the stage it was opened in, the opening statement's index in
  /// that stage's list, and whether that statement opens a loop or a branch. A block never spans
  /// the two lists, so the three facts travel together.
  struct OpenBlock {
    ShaderStage stage = ShaderStage::Vertex;
    uint32_t index = 0;
    IRStatementKind kind = IRStatementKind::ForLoopBegin;
  };
  std::vector<OpenBlock> openBlocks = {};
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
