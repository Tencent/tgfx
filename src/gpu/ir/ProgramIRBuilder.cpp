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

#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

ProgramIRBuilder::ProgramIRBuilder()
    : declarations(&state), values(&state), control(&state, &values) {
}

void ProgramIRBuilder::ReportMissing(const char* what) {
  state.Fail(std::string("the IR emitter is missing its ") + what);
}

// ── Interface declarations ────────────────────────────────────────────────────────────────────

ValueID ProgramIRBuilder::AddAttribute(AttributeIR attribute) {
  return declarations.AddAttribute(std::move(attribute));
}

ValueID ProgramIRBuilder::AddVarying(VaryingIR varying) {
  return declarations.AddVarying(std::move(varying));
}

ValueID ProgramIRBuilder::AddUniform(UniformIR uniform) {
  return declarations.AddUniform(std::move(uniform));
}

void ProgramIRBuilder::NameUniformBlock(ShaderStage stage, const std::string& name) {
  declarations.NameUniformBlock(stage, name);
}

void ProgramIRBuilder::EnterProcessor(uint32_t ownerIndex, std::string suffix) {
  declarations.EnterProcessor(ownerIndex, std::move(suffix));
}

ValueID ProgramIRBuilder::AddOpUniform(const std::string& baseName, SLType type, ShaderStage stage,
                                       uint32_t count) {
  return declarations.AddOpUniform(baseName, type, stage, count);
}

ValueID ProgramIRBuilder::AddSampler(SamplerIR sampler) {
  return declarations.AddSampler(std::move(sampler));
}

ValueID ProgramIRBuilder::FindAttribute(const std::string& name) const {
  return declarations.FindAttribute(name);
}

ValueID ProgramIRBuilder::FindUniform(const std::string& name) const {
  return declarations.FindUniform(name);
}

// ── Pure nodes ────────────────────────────────────────────────────────────────────────────────

ValueID ProgramIRBuilder::CreateConstant(float value, Precision precision) {
  return values.CreateConstant(value, precision);
}

ValueID ProgramIRBuilder::CreateIntConstant(int32_t value) {
  return values.CreateIntConstant(value);
}

ValueID ProgramIRBuilder::CreateBoolConstant(bool value) {
  return values.CreateBoolConstant(value);
}

ValueID ProgramIRBuilder::CreateUintConstant(uint32_t value) {
  return values.CreateUintConstant(value);
}

ValueID ProgramIRBuilder::CreateCompare(IRCompareOp op, ValueID left, ValueID right) {
  return values.CreateCompare(op, left, right);
}

ValueID ProgramIRBuilder::CreateLogical(IRLogicalOp op, const std::vector<ValueID>& args) {
  return values.CreateLogical(op, args);
}

ValueID ProgramIRBuilder::CreateSwizzle(ValueID source, std::string swizzle,
                                        std::string debugName) {
  return values.CreateSwizzle(source, std::move(swizzle), std::move(debugName));
}

ValueID ProgramIRBuilder::CreateSwizzle(ValueID source, const SwizzleMask& mask,
                                        std::string debugName) {
  return values.CreateSwizzle(source, mask, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateConstruct(SLType type, const std::vector<ValueID>& args) {
  return values.CreateConstruct(type, args);
}

ValueID ProgramIRBuilder::CreateBinary(IRBinaryOp op, ValueID left, ValueID right,
                                       std::string debugName) {
  return values.CreateBinary(op, left, right, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateDerivative(IRDerivativeOp op, ValueID operand) {
  return values.CreateDerivative(op, operand);
}

ValueID ProgramIRBuilder::CreateMath(IRMathOp op, const std::vector<ValueID>& args,
                                     std::string debugName) {
  return values.CreateMath(op, args, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateCall(OperatorID op, const std::vector<ValueID>& args,
                                     std::string debugName) {
  return values.CreateCall(op, args, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateBuiltin(IRBuiltin builtin) {
  return values.CreateBuiltin(builtin);
}

ValueID ProgramIRBuilder::CreateTextureSampleLod(ValueID sampler, ValueID coordinate, ValueID level,
                                                 std::string debugName) {
  return values.CreateTextureSampleLod(sampler, coordinate, level, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateTextureFetch(ValueID sampler, ValueID coordinate, ValueID level,
                                             std::string debugName) {
  return values.CreateTextureFetch(sampler, coordinate, level, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateTextureSize(ValueID sampler, ValueID level, std::string debugName) {
  return values.CreateTextureSize(sampler, level, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateTextureSampleGrad(ValueID sampler, ValueID coordinate, ValueID dPdx,
                                                  ValueID dPdy, std::string debugName) {
  return values.CreateTextureSampleGrad(sampler, coordinate, dPdx, dPdy, std::move(debugName));
}

ValueID ProgramIRBuilder::CreateTextureSample(ValueID sampler, ValueID coordinate,
                                              std::string debugName) {
  return values.CreateTextureSample(sampler, coordinate, std::move(debugName));
}

ValueID ProgramIRBuilder::Index(ValueID array, ValueID index) {
  return values.Index(array, index);
}

ValueID ProgramIRBuilder::MatrixColumn(ValueID matrix, ValueID index) {
  return values.MatrixColumn(matrix, index);
}

ValueID ProgramIRBuilder::CreateConvert(ValueID source, SLType target) {
  return values.CreateConvert(source, target);
}

ValueID ProgramIRBuilder::ReadDestinationColor() {
  return values.ReadDestinationColor();
}

// ── Slots ─────────────────────────────────────────────────────────────────────────────────────

ProgramIRBuilder::SlotID ProgramIRBuilder::CreateSlot(SLType type, std::string debugName) {
  return control.CreateSlot(type, std::move(debugName));
}

ValueID ProgramIRBuilder::ReadSlot(SlotID slot) {
  return control.ReadSlot(slot);
}

void ProgramIRBuilder::AssignSlot(SlotID slot, ValueID value) {
  control.AssignSlot(slot, value);
}

void ProgramIRBuilder::AssignSlotComponent(SlotID slot, const SwizzleMask& mask, ValueID value) {
  control.AssignSlotComponent(slot, mask, value);
}

// ── Effects ───────────────────────────────────────────────────────────────────────────────────

void ProgramIRBuilder::StoreColorOutput(ValueID src) {
  control.StoreColorOutput(src);
}

void ProgramIRBuilder::StorePosition(ValueID src) {
  control.StorePosition(src);
}

void ProgramIRBuilder::StoreVarying(ValueID varying, ValueID src) {
  control.StoreVarying(varying, src);
}

void ProgramIRBuilder::CreateDiscard(ValueID condition) {
  control.CreateDiscard(condition);
}

void ProgramIRBuilder::CreateDiscardWhen(ValueID condition) {
  control.CreateDiscardWhen(IRConditionOp::GreaterThanZero, condition, INVALID_VALUE_ID);
}

void ProgramIRBuilder::CreateDiscardWhen(IRConditionOp op, ValueID left, ValueID right) {
  control.CreateDiscardWhen(op, left, right);
}

void ProgramIRBuilder::CreateBreakWhen(ValueID condition) {
  control.CreateBreakWhen(IRConditionOp::GreaterThanZero, condition, INVALID_VALUE_ID);
}

void ProgramIRBuilder::CreateBreakWhen(IRConditionOp op, ValueID left, ValueID right) {
  control.CreateBreakWhen(op, left, right);
}

// ── Control ───────────────────────────────────────────────────────────────────────────────────

ProgramIRBuilder::ForScope::ForScope(ProgramIRBuilder* builder, ValueID init, ValueID bound,
                                     ValueID step, const std::string& counterName)
    : builder(builder) {
  counterValue = builder->control.BeginForLoop(init, bound, step, counterName);
}

ProgramIRBuilder::ForScope::~ForScope() {
  if (counterValue != INVALID_VALUE_ID) {
    builder->control.EndForLoop();
  }
}

ProgramIRBuilder::IfScope::IfScope(ProgramIRBuilder* builder, IRConditionOp op, ValueID left,
                                   ValueID right)
    : builder(builder) {
  isOpen = builder != nullptr && builder->control.BeginIf(op, left, right);
}

ProgramIRBuilder::IfScope::~IfScope() {
  if (isOpen) {
    builder->control.EndIf();
  }
}

void ProgramIRBuilder::SetStage(ShaderStage stage) {
  // A region belongs to one stage's list, so a switch inside it would leave its begin and its end
  // in different lists. Refusing it here keeps every region paired at all times.
  if (!state.openRegions.empty()) {
    state.Fail("the stage cannot change inside a loop or a branch");
    return;
  }
  if (state.Failed()) {
    return;
  }
  state.stage = stage;
}

void ProgramIRBuilder::SetOutputSwizzle(std::string swizzle) {
  state.outputSwizzle = std::move(swizzle);
}

}  // namespace tgfx
