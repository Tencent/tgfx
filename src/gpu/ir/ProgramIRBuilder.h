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
class ProgramIRBuilder {
 public:
  ProgramIRBuilder() = default;

  ValueID CreateValue(SLType type, Precision precision, IRValueKind kind,
                      std::string debugName = {});

  /// Returns the existing value for a name, or creates one. Resource and local names are unique
  /// after processor mangling, so this keeps the interface and the dual-write path on one ID.
  ValueID InternValue(const std::string& name, SLType type, Precision precision, IRValueKind kind);

  const IRValue* FindValue(const std::string& name) const;

  /// The spelling a value prints under (the mangled name for uniforms), for the few call sites the
  /// text-era signatures still take a name; empty for an unknown id.
  std::string ValueName(ValueID value) const;

  ValueID AddAttribute(AttributeIR attribute);

  ValueID AddVarying(VaryingIR varying);

  ValueID AddUniform(UniformIR uniform);

  /// Sets the processor context AddOpUniform registers under: the owner index and the name
  /// suffix the program assigns. ProgramBuilder's guard pairs every Enter with a Leave.
  void EnterProcessor(uint32_t ownerIndex, std::string suffix);

  void LeaveProcessor();

  /// Declares one operator uniform under the current processor context: the base name gains the
  /// context's suffix and owner, byte for byte the registration the UniformHandler route makes.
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


  ValueID CreateSwizzle(ValueID source, SLType type, std::string swizzle);

  ValueID CreateConstruct(SLType type, const std::vector<ValueID>& args);

  ValueID CreateBinary(IRBinaryOp op, SLType type, ValueID left, ValueID right,
                       std::string debugName = {});

  ValueID CreateCall(OperatorID op, SLType type, const std::vector<ValueID>& args,
                     std::string debugName = {});

  ValueID CreateBuiltin(IRBuiltin builtin, SLType type);

  ValueID CreateTextureSample(ValueID sampler, ValueID coordinate, SLType type,
                              std::string debugName = {}, SLType samplerType = SLType::Void,
                              int32_t samplerSwizzleCode = -1, bool subsetClamped = false,
                              ValueID strictSubset = INVALID_VALUE_ID,
                              ValueID drawSubset = INVALID_VALUE_ID);

  /// One element of an array uniform: the element's printed spelling is "arrayName[index]", so
  /// the value interns under that name while the array itself stays one declared uniform. The
  /// element type must match the array's element type.
  ValueID ArrayElementValue(ValueID array, uint32_t index, SLType elementType);

  void SetStage(ShaderStage stage);

  /// The render target's write swizzle ("aaaa" for an alpha-only target). StoreOutput applies it
  /// to the color output, so the channel the target keeps receives the right component.
  void SetOutputSwizzle(std::string swizzle);

  void Assign(LValue dst, ValueID src);

  /// Begins a runtime for loop: the statements pushed until the matching EndForLoop form the
  /// loop body. The counter registers as an int IR value under varName (the body references it
  /// by that name); the loop runs while counter <= bound, stepping by step.
  void BeginForLoop(const std::string& varName, ValueID init, ValueID bound, ValueID step);

  /// Closes the innermost open BeginForLoop.
  void EndForLoop();

  /// Opens a for loop whose end is bound to the scope: an early return between the calls cannot
  /// leave an unmatched loop in the statement stream.
  class ForScope {
   public:
    ForScope(ProgramIRBuilder* builder, const std::string& varName, ValueID init, ValueID bound,
             ValueID step);
    ~ForScope();
    ForScope(const ForScope&) = delete;
    ForScope& operator=(const ForScope&) = delete;

   private:
    ProgramIRBuilder* builder = nullptr;
  };

  /// Converts between int and float (the IR is strongly typed). The target picks the
  /// direction; a source already of the target type returns unchanged.
  ValueID CreateConvert(ValueID source, SLType target);

  void StoreOutput(ValueID dst, ValueID src);

  /// Marks the structural role a value plays in its stage (see IRStageRole). The emitters call
  /// this right after creating the value; the backends' semantic decisions read the role
  /// instead of matching the value's printed name.
  void MarkStageRole(ValueID value, IRStageRole role);

  void CreateDiscard(ValueID condition);

  void StoreVarying(LValue dst, ValueID src);

  ProgramIR& IR() {
    return ir;
  }

  const ProgramIR& IR() const {
    return ir;
  }

  void MarkFailed(std::string error) {
    failure = std::move(error);
  }

  bool Failed() const {
    return !failure.empty();
  }

  const std::string& Failure() const {
    return failure;
  }

 private:
  ValueID AddExpr(IRExpr expr, const std::string& debugName = {});

  bool HasUniformBinding(ShaderStage stage) const;

  UniformBlockIR& EnsureUniformBlock(ShaderStage stage, uint32_t binding);

  ProgramIR ir = {};
  std::string failure = {};
  ShaderStage currentStage = ShaderStage::Fragment;
  std::string outputSwizzle = {};
  std::unordered_map<std::string, ValueID> valuesByName = {};
  uint32_t processorOwner = NO_UNIFORM_OWNER;
  std::string processorSuffix = {};
  uint32_t nextAttributeLocation = 0;
  uint32_t nextVaryingLocation = 0;
  uint32_t nextSamplerBinding = 0;
  uint32_t vertexUniformCursor = 0;
  uint32_t fragmentUniformCursor = 0;
};

}  // namespace tgfx
