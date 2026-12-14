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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/emit/ShaderCtx.h"
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ProgramInfo.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ShaderVar.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

namespace {

/// A vec4 with the scalar in every component.
ValueID Splat4(ProgramIRBuilder* ir, ValueID scalar) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ir->CreateConstruct(SLType::Float4, {scalar, scalar, scalar, scalar});
}

/// The x and y of the fragment's framebuffer coordinate.
ValueID FragCoordXY(ProgramIRBuilder* ir) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ir->CreateSwizzle(ir->CreateBuiltin(IRBuiltin::FragCoord), "xy");
}

/// The vec4 every component of which is the float constant.
ValueID ConstantVec4(ProgramIRBuilder* ir, float value) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return Splat4(ir, ir->CreateConstant(value));
}

/// The zero vec4 an absent optional operator argument takes.
ValueID ZeroColorIR(ProgramIRBuilder* ir) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ConstantVec4(ir, 0.0f);
}

/// The identity mat3 an absent gamut transform takes.
ValueID IdentityMatrixIR(ProgramIRBuilder* ir) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  const auto zero = ir->CreateConstant(0.0f);
  const auto one = ir->CreateConstant(1.0f);
  return ir->CreateConstruct(SLType::Float3x3, {one, zero, zero, zero, one, zero, zero, zero, one});
}

}  // namespace

std::string ShaderCtx::MangleName(const std::string& name) const {
  if (programBuilder == nullptr) {
    return name;
  }
  return programBuilder->nameVariable(name);
}

Value<Float2> ShaderCtx::coordAttribute(const ShaderVar& var) const {
  if (ir == nullptr) {
    return {};
  }
  const auto value = ir->FindAttribute(var.name());
  if (value == INVALID_VALUE_ID) {
    ir->MarkFailed("the attribute '" + var.name() + "' is not declared");
    return {};
  }
  // A coordinate attribute may carry more than two components (a position with a coverage channel),
  // and every transform reads its xy. This is the one narrowing the context performs on its own,
  // and the method's name says so.
  if (var.type() == SLType::Float2) {
    return Value<Float2>::Make(ir, value);
  }
  if (SLTypeComponentCount(var.type()) < 2) {
    ir->MarkFailed("the attribute '" + var.name() + "' has fewer than two components");
    return {};
  }
  return Value<Float2>::Make(ir, ir->CreateSwizzle(value, "xy"));
}

ShaderCtx::SamplerKind ShaderCtx::samplerKind(SamplerHandle handle) const {
  if (ir == nullptr || programBuilder == nullptr) {
    return SamplerKind::Texture2D;
  }
  const auto id = programBuilder->samplerValue(handle);
  if (id == INVALID_VALUE_ID || id >= ir->IR().values.size()) {
    return SamplerKind::Texture2D;
  }
  switch (ir->IR().values[id].type) {
    case SLType::Texture2DRectSampler:
      return SamplerKind::TextureRect;
    case SLType::TextureExternalSampler:
      return SamplerKind::TextureExternal;
    default:
      return SamplerKind::Texture2D;
  }
}

Value<Float4> ShaderCtx::ReadSample(ValueID sampler, Value<Float2> coord,
                                    const Swizzle& swizzle) const {
  if (ir == nullptr) {
    return {};
  }
  const auto sample = ir->CreateTextureSample(sampler, ValueAccess::Id(coord), "");
  if (sample == INVALID_VALUE_ID) {
    return {};
  }
  // A format that needs no channel selection adds no node, so an identity swizzle reads unchanged.
  if (swizzle != Swizzle::RGBA()) {
    return Value<Float4>::Make(ir, ir->CreateSwizzle(sample, swizzle.c_str()));
  }
  return Value<Float4>::Make(ir, sample);
}

Value<Texture2D> ShaderCtx::samplerOf(SamplerHandle handle) const {
  if (ir == nullptr || programBuilder == nullptr) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  const auto id = programBuilder->samplerValue(handle);
  if (id == INVALID_VALUE_ID || id >= ir->IR().values.size()) {
    ir->ReportMissing("sampler value");
    return {};
  }
  // A sampler is registered under the type its texture format needs, so a reader that assumes the
  // 2D reader rejects the rect and external ones instead of sampling them through the wrong type.
  if (ir->IR().values[id].type != SLType::Texture2DSampler) {
    ir->MarkFailed("the sampler is not a 2D texture sampler");
    return {};
  }
  return Value<Texture2D>::Make(ir, id);
}

Value<Float4> ShaderCtx::sample(SamplerHandle handle, Value<Float2> coord) const {
  if (ir == nullptr || programBuilder == nullptr) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  const auto id = programBuilder->samplerValue(handle);
  if (id == INVALID_VALUE_ID || id >= ir->IR().values.size()) {
    ir->ReportMissing("sampler value");
    return {};
  }
  // The read follows the sampler's registered type: the node records it so the dialect can reject a
  // rect or an external read it has no spelling for, and the handle carries no type for the caller
  // to state.
  const auto swizzle =
      programBuilder != nullptr ? programBuilder->samplerSwizzle(handle) : Swizzle::RGBA();
  return ReadSample(id, coord, swizzle);
}

ValueID ShaderCtx::samplerValueOf(SamplerHandle handle) const {
  return programBuilder != nullptr ? programBuilder->samplerValue(handle) : INVALID_VALUE_ID;
}

Value<Float2> ShaderCtx::clampToSubsets(Value<Float2> coord, Value<Float4> strictSubset,
                                        Value<Float4> drawSubset) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float2>::Make(
      ir, ClampToSubsetsIR(ir, ValueAccess::Id(coord), ValueAccess::Id(strictSubset),
                           ValueAccess::Id(drawSubset)));
}

Value<Float2> ShaderCtx::perspCoord(size_t index) const {
  if (ir == nullptr || rawCoords == nullptr || index >= rawCoordCount) {
    if (ir != nullptr) {
      ir->ReportMissing("transformed coordinate");
    }
    return {};
  }
  return Value<Float2>::Make(ir, EmitPerspCoordIR(ir, rawCoords[index]));
}

Value<Float2> ShaderCtx::textureCoord(size_t index) const {
  // The projection is minted first either way, so a read that a parent overrides still records the
  // same statements it did when the two steps were spelled out at the call site.
  const auto projected = perspCoord(index);
  const auto overrideCoord = coordOverride();
  return overrideCoord.valid() ? overrideCoord : projected;
}

Value<Float2> ShaderCtx::coordOverride() const {
  // An optional value: a top-level processor has none, and asking for it is not a fault.
  if (ir == nullptr || rawCoordinateOverride == INVALID_VALUE_ID) {
    return {};
  }
  return Value<Float2>::Make(ir, rawCoordinateOverride);
}

Value<Float4> ShaderCtx::strictSubset() const {
  // An optional value: a draw that published no strict subset is not a fault.
  if (ir == nullptr || rawSubset == INVALID_VALUE_ID) {
    return {};
  }
  return Value<Float4>::Make(ir, rawSubset);
}

Value<Float4> ShaderCtx::input() const {
  if (ir == nullptr || rawInput == INVALID_VALUE_ID) {
    if (ir != nullptr) {
      ir->ReportMissing("input value");
    }
    return {};
  }
  return Value<Float4>::Make(ir, rawInput);
}

Value<Float4> ShaderCtx::inputOrWhite() const {
  if (ir == nullptr) {
    return {};
  }
  if (rawInput != INVALID_VALUE_ID) {
    return Value<Float4>::Make(ir, rawInput);
  }
  return one();
}

Value<Float4> ShaderCtx::inputCoverageOrWhite() const {
  if (ir == nullptr) {
    return {};
  }
  return rawInputCoverage != INVALID_VALUE_ID ? Value<Float4>::Make(ir, rawInputCoverage) : one();
}

Value<Float4> ShaderCtx::inputCoverage() const {
  if (ir == nullptr || rawInputCoverage == INVALID_VALUE_ID) {
    if (ir != nullptr) {
      ir->ReportMissing("xfer input coverage value");
    }
    return {};
  }
  return Value<Float4>::Make(ir, rawInputCoverage);
}

void ShaderCtx::discard(Value<Float4> coverage) const {
  if (ir == nullptr) {
    return;
  }
  if (!coverage.valid()) {
    ir->ReportMissing("xfer discard coverage value");
    return;
  }
  ir->CreateDiscard(ValueAccess::Id(coverage));
}

void ShaderCtx::discardWhen(Value<Float1> test) const {
  if (ir == nullptr) {
    return;
  }
  if (!test.valid()) {
    ir->ReportMissing("conditional discard test");
    return;
  }
  ir->CreateDiscardWhen(ValueAccess::Id(test));
}

void ShaderCtx::breakWhen(Value<Float1> test) const {
  if (ir == nullptr) {
    return;
  }
  if (!test.valid()) {
    ir->ReportMissing("conditional break test");
    return;
  }
  ir->CreateBreakWhen(ValueAccess::Id(test));
}

Value<Float1> ShaderCtx::subtract(Value<Float1> left, Value<Float1> right) const {
  if (ir == nullptr) {
    return {};
  }
  if (!left.valid() || !right.valid()) {
    ir->ReportMissing("subtract operand");
    return {};
  }
  return Value<Float1>::Make(
      ir, ir->CreateBinary(IRBinaryOp::Sub, ValueAccess::Id(left), ValueAccess::Id(right)));
}

Value<Float4> ShaderCtx::sampleDestination(Value<Float2> coord) const {
  if (ir == nullptr || !destinationSampler.isValid()) {
    if (ir != nullptr) {
      ir->ReportMissing("destination sampler");
    }
    return {};
  }
  return sample(destinationSampler, coord);
}

bool ShaderCtx::supportsFramebufferFetch() const {
  if (programBuilder == nullptr) {
    return false;
  }
  const auto* caps = programBuilder->getContext()->shaderCaps();
  return caps != nullptr && caps->frameBufferFetchSupport;
}

bool ShaderCtx::requiresUniformControlFlow() const {
  if (programBuilder == nullptr) {
    return false;
  }
  const auto* caps = programBuilder->getContext()->shaderCaps();
  return caps != nullptr && caps->requiresUniformControlFlow;
}

Value<Float4> ShaderCtx::destinationColor() const {
  if (ir == nullptr) {
    return {};
  }
  // The framebuffer fetch binds this local in the shell, so the emission interns it by name and
  // marks the role: a caller that reads it twice lands on the one value the shell binds.
  const auto id = ir->InternValue(CUSTOM_COLOR_OUTPUT_NAME, SLType::Float4, Precision::High,
                                  IRValueKind::Local);
  if (id == INVALID_VALUE_ID) {
    return {};
  }
  ir->MarkStageRole(id, IRStageRole::DestinationColor);
  return Value<Float4>::Make(ir, id);
}

Value<Float2> ShaderCtx::fragCoord() const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float2>::Make(ir, FragCoordXY(ir));
}

Value<Float4> ShaderCtx::zero() const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir, ZeroColorIR(ir));
}

Value<Float4> ShaderCtx::one() const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir, ConstantVec4(ir, 1.0f));
}

Value<Float1> ShaderCtx::constant(float value) const {
  return Float(ir, value);
}

Value<Int1> ShaderCtx::constant(int32_t value) const {
  return Int(ir, value);
}

Value<Float4> ShaderCtx::splatCoverage(Value<Float1> coverage) const {
  if (ir == nullptr || !coverage.valid()) {
    return Value<Float4>();
  }
  return Value<Float4>::Make(ir, Splat4(ir, ValueAccess::Id(coverage)));
}

void ShaderCtx::position(Value<Float4> clipSpace) const {
  if (ir == nullptr) {
    return;
  }
  // The clip-space position is a stage target, so the body never declares it: a language that keeps
  // it in its own stage output writes there, and GLSL prints this name. The spelling is the stage's,
  // not a key anything resolves by. Interning keeps a second call on the one target instead of
  // silently overwriting the first.
  const auto value =
      ir->InternValue("gl_Position", SLType::Float4, Precision::High, IRValueKind::Local);
  if (value == INVALID_VALUE_ID) {
    return;
  }
  ir->MarkStageRole(value, IRStageRole::VertexPosition);
  ir->StoreOutput(value, clipSpace);
}

void ShaderCtx::transformedPosition(Value<Float3x3> matrix, Value<Float2> position,
                                    Value<Float2> offset) const {
  if (ir == nullptr) {
    return;
  }
  const auto rtAdjust = uniform<Float4>(RTAdjustName);
  if (!position.valid() || !rtAdjust.valid()) {
    return;
  }
  // A processor without an offset passes a zero vector: the addition is exact, so the emitted math
  // stays bit-identical to the offset-free spelling.
  const auto zero = constant(0.0f);
  const auto offsetValue = offset.valid() ? offset : construct<Float2>(zero, zero);
  const auto modelView = matrix.valid() ? matrix : Value<Float3x3>::Make(ir, IdentityMatrixIR(ir));
  const auto ndc = TransformPositionOp::Emit(*this, modelView, position, offsetValue);
  const auto shifted = ndc * rtAdjust.Select<Float2>("xz") + rtAdjust.Select<Float2>("yw");
  this->position(construct<Float4>(shifted, zero, constant(1.0f)));
}

void ShaderCtx::toFragment() const {
  if (ir != nullptr) {
    ir->SetStage(ShaderStage::Fragment);
  }
}

SamplerHandle ShaderCtx::samplerHandle(size_t index) const {
  if (programBuilder == nullptr || rawOwner == nullptr) {
    return {};
  }
  size_t count = 0;
  const auto* slice = programBuilder->samplerSlice(rawOwner, &count);
  if (slice == nullptr || index >= count) {
    return {};
  }
  return slice[index];
}

const CoordValue* ShaderCtx::ChildCoords(size_t childIndex, size_t* count) const {
  *count = 0;
  if (rawOwner == nullptr || rawCoords == nullptr || childIndex >= rawOwner->numChildProcessors()) {
    return nullptr;
  }
  FragmentProcessor::TransformedCoordVars coords(rawOwner, rawCoords);
  const auto childCoords = coords.childInputs(childIndex);
  *count = childCoords.count();
  return childCoords.data();
}

const SamplerHandle* ShaderCtx::ChildSamplers(size_t childIndex, size_t* count) const {
  *count = 0;
  if (programBuilder == nullptr || rawOwner == nullptr ||
      childIndex >= rawOwner->numChildProcessors()) {
    return nullptr;
  }
  // The run was recorded when the child registered its samplers, so the lookup is a map access
  // instead of a subtree walk that has to agree with the registration order.
  return programBuilder->samplerSlice(rawOwner->childProcessor(childIndex), count);
}

Value<Float2> ShaderCtx::childCoord(size_t childIndex, size_t coordIndex) const {
  if (ir == nullptr) {
    return {};
  }
  size_t count = 0;
  const auto* coords = ChildCoords(childIndex, &count);
  if (coords == nullptr || coordIndex >= count) {
    fail("child transformed coordinate");
    return {};
  }
  // The wrapper checks the coordinate's declared width, so a coordinate that is not a vec2 fails
  // here instead of being read as one.
  return Value<Float2>::Make(ir, coords[coordIndex].value());
}

Value<Float2> ShaderCtx::childProjectedCoord(size_t childIndex, size_t coordIndex) const {
  if (ir == nullptr) {
    return {};
  }
  size_t count = 0;
  const auto* coords = ChildCoords(childIndex, &count);
  if (coords == nullptr || coordIndex >= count) {
    fail("child transformed coordinate");
    return {};
  }
  return Value<Float2>::Make(ir, EmitPerspCoordIR(ir, coords[coordIndex]));
}

SamplerHandle ShaderCtx::childSamplerHandle(size_t childIndex, size_t samplerIndex) const {
  size_t count = 0;
  const auto* samplers = ChildSamplers(childIndex, &count);
  if (samplers == nullptr || samplerIndex >= count) {
    return {};
  }
  return samplers[samplerIndex];
}

void ShaderCtx::publishStrictSubset(Value<Float4> subset) {
  if (subset.valid()) {
    rawPublishedSubset = ValueAccess::Id(subset);
  }
}

Value<Float4> ShaderCtx::applySamplerSwizzle(SamplerHandle handle, Value<Float4> value) const {
  const auto swizzle =
      programBuilder != nullptr ? programBuilder->samplerSwizzle(handle) : Swizzle::RGBA();
  if (ir == nullptr || !value.valid() || swizzle == Swizzle::RGBA()) {
    return value;
  }
  return Value<Float4>::Make(ir, ir->CreateSwizzle(ValueAccess::Id(value), swizzle.c_str()));
}

int ShaderCtx::samplerReadSwizzleMode(SamplerHandle handle) const {
  if (programBuilder == nullptr) {
    return 0;
  }
  const auto swizzle = programBuilder->samplerSwizzle(handle);
  if (swizzle == Swizzle::RRRA()) {
    return 1;
  }
  if (swizzle == Swizzle::RGRG()) {
    return 2;
  }
  if (swizzle == Swizzle::RRRR()) {
    return 3;
  }
  return 0;
}

Value<Float3x3> ShaderCtx::identityMatrix() const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float3x3>::Make(ir, IdentityMatrixIR(ir));
}

bool ShaderCtx::is2DSampler(SamplerHandle handle) const {
  if (programBuilder == nullptr) {
    return false;
  }
  return programBuilder->samplerVariable(handle).type() == SLType::Texture2DSampler;
}

SamplerHandle ShaderCtx::makeSampler(std::shared_ptr<Texture> texture,
                                     const std::string& name) const {
  if (programBuilder == nullptr) {
    return {};
  }
  return programBuilder->makeSampler(std::move(texture), name);
}

ShaderCtx::ProcessorScope ShaderCtx::processorScope(const FragmentProcessor* child) const {
  if (child == nullptr || programBuilder == nullptr) {
    return ProcessorScope(nullptr);
  }
  programBuilder->enterProcessorScope(child);
  return ProcessorScope(programBuilder);
}

ShaderCtx::ProcessorScope::ProcessorScope(ProgramBuilder* programBuilder)
    : programBuilder_(programBuilder) {
}

ShaderCtx::ProcessorScope::~ProcessorScope() {
  if (programBuilder_ != nullptr) {
    programBuilder_->leaveProcessorScope();
  }
}

ShaderCtx::ChildScope ShaderCtx::enterChild(const FragmentProcessor* child, size_t childIndex,
                                            Value<Float4> inputColor,
                                            Value<Float2> coordinateOverride) const {
  ShaderCtx childCtx = *this;
  if (child == nullptr || programBuilder == nullptr || ir == nullptr) {
    return ChildScope(childCtx, nullptr);
  }
  // The scope has to be entered before anything the child registers: the mangler and the uniform
  // owner both read the processor on top of the stack.
  programBuilder->enterProcessorScope(child);

  childCtx.rawCoords = ChildCoords(childIndex, &childCtx.rawCoordCount);
  childCtx.rawOwner = child;

  // A non-default input becomes a local minted inside the child's scope, so its mangled name is
  // unique to the child. The local must carry the parent-side value: without the assignment the IR
  // printer sees an unresolved name.
  if (inputColor.valid()) {
    std::string inputName = "_childInput";
    inputName += programBuilder->getProgramInfo()->getMangledSuffix(child);
    auto childInput = childCtx.namedLocal<Float4>(inputName);
    childInput.assign(inputColor);
    childCtx.rawInput = ValueAccess::Id(childInput.handle());
  } else {
    // An omitted input is the retired text route's vec4(1.0), not the parent's own color and not a
    // missing value: strict children read it through input(), and modulating children multiply by
    // it. Copying the parent context would leak the chain color into a child that starts its own
    // chain, so the default is minted here as a valid white constant.
    childCtx.rawInput = ValueAccess::Id(childCtx.one());
  }
  childCtx.rawCoordinateOverride =
      coordinateOverride.valid() ? ValueAccess::Id(coordinateOverride) : INVALID_VALUE_ID;
  return ChildScope(childCtx, child);
}

ShaderCtx::ChildScope::ChildScope(ShaderCtx child, const FragmentProcessor* childProcessor)
    : child_(std::move(child)), childProcessor_(childProcessor) {
}

ShaderCtx::ChildScope::~ChildScope() {
  if (childProcessor_ != nullptr && child_.programBuilder != nullptr) {
    child_.programBuilder->leaveProcessorScope();
  }
}

void ShaderCtx::fail(std::string reason) const {
  if (ir != nullptr) {
    ir->MarkFailed(std::move(reason));
  }
}

}  // namespace tgfx
