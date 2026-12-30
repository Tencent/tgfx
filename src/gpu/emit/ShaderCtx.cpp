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
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/ShaderResources.h"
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

SLType AttributeType(VertexFormat format) {
  switch (format) {
    case VertexFormat::Float:
    case VertexFormat::UByteNormalized:
      return SLType::Float;
    case VertexFormat::Float2:
    case VertexFormat::UByte2Normalized:
      return SLType::Float2;
    case VertexFormat::Float3:
    case VertexFormat::UByte3Normalized:
      return SLType::Float3;
    case VertexFormat::Float4:
    case VertexFormat::UByte4Normalized:
      return SLType::Float4;
    case VertexFormat::Half:
      return SLType::Half;
    case VertexFormat::Half2:
      return SLType::Half2;
    case VertexFormat::Half3:
      return SLType::Half3;
    case VertexFormat::Half4:
      return SLType::Half4;
    case VertexFormat::Int:
      return SLType::Int;
    case VertexFormat::Int2:
      return SLType::Int2;
    case VertexFormat::Int3:
      return SLType::Int3;
    case VertexFormat::Int4:
      return SLType::Int4;
  }
  return SLType::Void;
}

ShaderCtx ShaderCtx::ForGeometry(ProgramIRBuilder& ir, const ShaderResources& resources,
                                 const Processor* owner, std::vector<CoordValue>* coordSink) {
  ShaderCtx ctx(ir);
  ctx.resources = &resources;
  ctx.geometrySamplerOwner = owner;
  ctx.rawCoordSink = coordSink;
  return ctx;
}

ShaderCtx ShaderCtx::ForFragment(ProgramIRBuilder& ir, const ShaderResources& resources,
                                 const FragmentProcessor* owner, const CoordValue* coords,
                                 ValueID input) {
  ShaderCtx ctx(ir);
  ctx.resources = &resources;
  ctx.rawInput = input;
  ctx.children.setOwner(owner);
  ctx.children.setCoords(coords, coords ? owner->numCoordTransforms() : 0);
  return ctx;
}

ShaderCtx ShaderCtx::ForXfer(ProgramIRBuilder& ir, const ShaderResources& resources, ValueID input,
                             ValueID coverage, SamplerHandle destination) {
  ShaderCtx ctx(ir);
  ctx.resources = &resources;
  ctx.rawInput = input;
  ctx.rawInputCoverage = coverage;
  ctx.destinationSampler = destination;
  return ctx;
}

Value<Float2> ShaderCtx::coordAttribute(const Attribute& input) const {
  if (ir == nullptr) {
    return {};
  }
  const auto value = ir->FindAttribute(input.name());
  if (value == INVALID_VALUE_ID) {
    ir->MarkFailed("the attribute '" + input.name() + "' is not declared");
    return {};
  }
  // A coordinate attribute may carry more than two components (a position with a coverage channel),
  // and every transform reads its xy. This is the one narrowing the context performs on its own,
  // and the method's name says so.
  const auto type = AttributeType(input.format());
  if (type == SLType::Float2) {
    return Value<Float2>::Make(ir, value);
  }
  if (SLTypeComponentCount(type) < 2) {
    ir->MarkFailed("the attribute '" + input.name() + "' has fewer than two components");
    return {};
  }
  return Value<Float2>::Make(ir, ir->CreateSwizzle(value, "xy"));
}

Value<Float4> ShaderCtx::ReadSample(ValueID sampler, Value<Float2> coord, const Swizzle& swizzle,
                                    const char* name) const {
  if (ir == nullptr) {
    return {};
  }
  const auto sample =
      ir->CreateTextureSample(sampler, ValueAccess::Use(ir, coord), name != nullptr ? name : "");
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
  const auto id = requireSamplerValue(handle);
  if (id == INVALID_VALUE_ID) {
    return {};
  }
  // A sampler is registered under the type its texture format needs, so a caller that assumes a
  // 2D sampler rejects the rect and external ones instead of sampling them through the wrong type.
  if (ir->IR().values[id].type != SLType::Texture2DSampler) {
    ir->MarkFailed("the sampler is not a 2D texture sampler");
    return {};
  }
  return Value<Texture2D>::Make(ir, id);
}

Value<Float4> ShaderCtx::sample(SamplerHandle handle, Value<Float2> coord, const char* name) const {
  const auto id = requireSamplerValue(handle);
  if (id == INVALID_VALUE_ID) {
    return {};
  }
  // The read follows the sampler's registered type: the node records it so the dialect can reject a
  // rect or an external read it has no spelling for, and the handle carries no type for the caller
  // to state.
  return ReadSample(id, coord, resources->samplerSwizzle(handle), name);
}

ValueID ShaderCtx::requireSamplerValue(SamplerHandle handle) const {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  const auto id = samplerValueOf(handle);
  if (id == INVALID_VALUE_ID || id >= ir->IR().values.size()) {
    ir->ReportMissing("sampler value");
    return INVALID_VALUE_ID;
  }
  return id;
}

ValueID ShaderCtx::samplerValueOf(SamplerHandle handle) const {
  return resources != nullptr ? resources->samplerValue(handle) : INVALID_VALUE_ID;
}

Value<Float2> ShaderCtx::perspCoord(size_t index) const {
  if (ir == nullptr || children.coords() == nullptr || index >= children.coordCount()) {
    if (ir != nullptr) {
      ir->ReportMissing("transformed coordinate");
    }
    return {};
  }
  return Value<Float2>::Make(ir, EmitPerspCoordIR(ir, children.coords()[index]));
}

Value<Float2> ShaderCtx::textureCoord(size_t index, Value<Float4> drawSubset) const {
  const auto projected = perspCoord(index);
  if (!projected.valid()) {
    return {};
  }
  const auto overrideCoord = coordOverride();
  const auto coord = overrideCoord.valid() ? overrideCoord : projected;
  const auto strictSubset = children.coords()[index].subset();
  return Value<Float2>::Make(ir, ClampToSubsetsIR(ir, ValueAccess::Use(ir, coord), strictSubset,
                                                  ValueAccess::Use(ir, drawSubset)));
}

Value<Float4> ShaderCtx::strictSubset(size_t index) const {
  if (ir == nullptr || children.coords() == nullptr || index >= children.coordCount() ||
      children.coords()[index].subset() == INVALID_VALUE_ID) {
    fail("missing strict texture subset");
    return {};
  }
  return Value<Float4>::Make(ir, children.coords()[index].subset());
}

Value<Float4> ShaderCtx::insetSubset(Value<Float4> bounds, Value<Float2> inset) const {
  const auto center = (bounds.xy() + bounds.zw()) * constant(0.5f);
  return construct<Float4>(Min(bounds.xy() + inset, center), Max(bounds.zw() - inset, center));
}

Value<Float2> ShaderCtx::coordOverride() const {
  // An optional value: a top-level processor has none, and asking for it is not a fault.
  if (ir == nullptr || rawCoordinateOverride == INVALID_VALUE_ID) {
    return {};
  }
  return Value<Float2>::Make(ir, rawCoordinateOverride);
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
  ir->CreateDiscard(ValueAccess::Use(ir, coverage));
}

void ShaderCtx::discardWhen(const Cond& condition) const {
  if (ir == nullptr) {
    return;
  }
  if (!condition.valid() || condition.ir_ != ir) {
    ir->ReportMissing("conditional discard test");
    return;
  }
  ir->CreateDiscardWhen(condition.op_, condition.left_, condition.right_);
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
  return resources && resources->caps.framebufferFetch;
}

bool ShaderCtx::requiresUniformControlFlow() const {
  return resources && resources->caps.requiresUniformControlFlow;
}

Value<Float4> ShaderCtx::destinationColor() const {
  if (ir == nullptr) {
    return {};
  }
  // The framebuffer fetch is a read node, so the shell binds its spelling and every later read
  // spells the same builtin.
  auto color = ir->ReadDestinationColor();
  if (resources && resources->caps.destinationReadSwizzle != Swizzle::RGBA()) {
    color = ir->CreateSwizzle(color, resources->caps.destinationReadSwizzle.c_str());
  }
  return Value<Float4>::Make(ir, color);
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
  return Value<Float4>::Make(ir, Splat4(ir, ValueAccess::Use(ir, coverage)));
}

void ShaderCtx::position(Value<Float4> clipSpace) const {
  if (ir == nullptr) {
    return;
  }
  // The clip-space position is a stage target, so the body never declares it: a language that keeps
  // it in its own stage output writes there, and GLSL prints its builtin name.
  ir->StorePosition(ValueAccess::Use(ir, clipSpace));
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
  const auto ndc = ops::TransformPosition(*this, modelView, position, offsetValue);
  const auto shifted = ndc * rtAdjust.Select<Float2>("xz") + rtAdjust.Select<Float2>("yw");
  this->position(construct<Float4>(shifted, zero, constant(1.0f)));
}

void ShaderCtx::toFragment() const {
  if (ir != nullptr) {
    ir->SetStage(ShaderStage::Fragment);
  }
}

SamplerHandle ShaderCtx::samplerHandle(size_t index) const {
  const Processor* owner = children.owner() ? children.owner() : geometrySamplerOwner;
  if (resources == nullptr || owner == nullptr) {
    return {};
  }
  return resources->samplerAt(owner, index);
}

Value<Float2> ShaderCtx::childCoord(size_t childIndex, size_t coordIndex) const {
  return children.childCoord(ir, childIndex, coordIndex);
}

Value<Float2> ShaderCtx::childProjectedCoord(size_t childIndex, size_t coordIndex) const {
  return children.childProjectedCoord(ir, childIndex, coordIndex);
}

int ShaderCtx::samplerReadSwizzleMode(SamplerHandle handle) const {
  if (resources == nullptr) {
    return 0;
  }
  const auto swizzle = resources->samplerSwizzle(handle);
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

ShaderCtx::ChildScope ShaderCtx::enterChild(const FragmentProcessor* child, size_t childIndex,
                                            Value<Float4> inputColor,
                                            Value<Float2> coordinateOverride) const {
  ShaderCtx childCtx = *this;
  if (child == nullptr || resources == nullptr || ir == nullptr) {
    return ChildScope({}, NO_UNIFORM_OWNER);
  }
  const auto owner = resources->processorOwner(child);
  if (owner == NO_UNIFORM_OWNER) {
    fail("unregistered child processor");
    return ChildScope({}, NO_UNIFORM_OWNER);
  }

  size_t childCoordCount = 0;
  const auto* childCoords = children.childCoords(childIndex, &childCoordCount);
  childCtx.children.setOwner(child);
  childCtx.children.setCoords(childCoords, childCoordCount);

  // A non-default input is the parent's own value, which the child reads directly: the program is
  // single assignment, so no alias has to be minted for it.
  if (inputColor.valid()) {
    childCtx.rawInput = ValueAccess::Use(ir, inputColor);
  } else {
    // An omitted input is the retired text route's vec4(1.0), not the parent's own color and not a
    // missing value: strict children read it through input(), and modulating children multiply by
    // it. Copying the parent context would leak the chain color into a child that starts its own
    // chain, so the default is minted here as a valid white constant.
    childCtx.rawInput = ValueAccess::Use(ir, childCtx.one());
  }
  childCtx.rawCoordinateOverride =
      coordinateOverride.valid() ? ValueAccess::Use(ir, coordinateOverride) : INVALID_VALUE_ID;
  return ChildScope(childCtx, owner);
}

ShaderCtx::ChildScope::ChildScope(ShaderCtx child, uint32_t owner)
    : child_(std::move(child)), scope(child_.ir, owner) {
}

void ShaderCtx::fail(std::string reason) const {
  if (ir != nullptr) {
    ir->MarkFailed(std::move(reason));
  }
}

}  // namespace tgfx
