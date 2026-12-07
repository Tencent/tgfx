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
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ShaderVar.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {

std::string ShaderCtx::MangleName(const std::string& name) const {
  if (programBuilder == nullptr) {
    return name;
  }
  return programBuilder->nameVariable(name);
}

std::string ShaderCtx::declaredName(const std::string& name) const {
  return MangleName(name);
}

Value<Float4> ShaderCtx::uniform4(const std::string& name) const {
  if (ir == nullptr) {
    return {};
  }
  const auto value = ir->FindUniform(name);
  if (value == INVALID_VALUE_ID) {
    ir->MarkFailed("the uniform '" + name + "' is not declared");
    return {};
  }
  return Value<Float4>::Make(ir, value);
}

Value<Float3x3> ShaderCtx::vertexUniform3x3(const std::string& name) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float3x3>::Make(ir, ir->AddOpUniform(name, SLType::Float3x3, ShaderStage::Vertex));
}

void ShaderCtx::varyingFrom(const Value<Float4>& varying, const ShaderVar& source) const {
  if (ir == nullptr) {
    return;
  }
  const auto value = ir->FindAttribute(source.name());
  if (value == INVALID_VALUE_ID) {
    ir->MarkFailed("the varying source '" + source.name() + "' is not a declared attribute");
    return;
  }
  ir->StoreVarying({ValueAccess::Id(varying), ""}, value);
}

void ShaderCtx::varyingFrom(const Value<Float2>& varying, const ShaderVar& source) const {
  if (ir == nullptr) {
    return;
  }
  const auto value = ir->FindAttribute(source.name());
  if (value == INVALID_VALUE_ID) {
    ir->MarkFailed("the varying source '" + source.name() + "' is not a declared attribute");
    return;
  }
  ir->StoreVarying({ValueAccess::Id(varying), ""}, value);
}

void ShaderCtx::varyingFrom(const Varying& varying, const ShaderVar& source) const {
  if (ir == nullptr) {
    return;
  }
  const auto value = ir->FindAttribute(source.name());
  if (value == INVALID_VALUE_ID) {
    ir->MarkFailed("the varying source '" + source.name() + "' is not a declared attribute");
    return;
  }
  ir->StoreVarying({varying.value(), ""}, value);
}

Value<Float2> ShaderCtx::affineVarying(const std::string& name) const {
  return varying2(name);
}

Value<Float3> ShaderCtx::perspVarying(const std::string& name) const {
  return varying3(name);
}

Value<Float2> ShaderCtx::varying2(const std::string& name, bool isFlat) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float2>::Make(
      ir, ir->AddVarying({MangleName(name), SLType::Float2, Precision::High, 0, isFlat}));
}

Value<Float3> ShaderCtx::varying3(const std::string& name, bool isFlat) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float3>::Make(
      ir, ir->AddVarying({MangleName(name), SLType::Float3, Precision::High, 0, isFlat}));
}

Value<Float4> ShaderCtx::varying4(const std::string& name, bool isFlat) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(
      ir, ir->AddVarying({MangleName(name), SLType::Float4, Precision::High, 0, isFlat}));
}

Value<Float2> ShaderCtx::attribute2(const ShaderVar& var) const {
  if (ir == nullptr) {
    return {};
  }
  const auto value = ir->FindAttribute(var.name());
  if (value == INVALID_VALUE_ID) {
    ir->MarkFailed("the attribute '" + var.name() + "' is not declared");
    return {};
  }
  // The declared width is a runtime fact, so a caller that asks for the wrong one is caught here
  // rather than reading components the attribute never carried.
  if (var.type() != SLType::Float2) {
    ir->MarkFailed("the attribute '" + var.name() + "' is not a vec2");
    return {};
  }
  return Value<Float2>::Make(ir, value);
}

Value<Float4> ShaderCtx::attribute4(const ShaderVar& var) const {
  if (ir == nullptr) {
    return {};
  }
  const auto value = ir->FindAttribute(var.name());
  if (value == INVALID_VALUE_ID) {
    ir->MarkFailed("the attribute '" + var.name() + "' is not declared");
    return {};
  }
  if (var.type() != SLType::Float4) {
    ir->MarkFailed("the attribute '" + var.name() + "' is not a vec4");
    return {};
  }
  return Value<Float4>::Make(ir, value);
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

Value<Texture2D> ShaderCtx::sampler(size_t index) const {
  if (ir == nullptr || rawSamplers == nullptr || index >= rawSamplerCount ||
      rawSamplerValues == nullptr || rawSamplers[index].toIndex() >= rawSamplerValues->size()) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  return Value<Texture2D>::Make(ir, (*rawSamplerValues)[rawSamplers[index].toIndex()]);
}

Value<Float4> ShaderCtx::read(Value<Texture2D> sampler, Value<Float2> coord) const {
  return ReadSample(ValueAccess::Id(sampler), coord, Swizzle::RGBA());
}

ShaderCtx::SamplerKind ShaderCtx::samplerKind(SamplerHandle handle) const {
  if (ir == nullptr || rawSamplerValues == nullptr ||
      handle.toIndex() >= rawSamplerValues->size()) {
    return SamplerKind::Texture2D;
  }
  const auto id = (*rawSamplerValues)[handle.toIndex()];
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

Value<Texture2DRect> ShaderCtx::samplerRect(size_t index) const {
  if (ir == nullptr || rawSamplers == nullptr || index >= rawSamplerCount ||
      rawSamplerValues == nullptr || rawSamplers[index].toIndex() >= rawSamplerValues->size()) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  return Value<Texture2DRect>::Make(ir, (*rawSamplerValues)[rawSamplers[index].toIndex()]);
}

Value<TextureExternal> ShaderCtx::samplerExternal(size_t index) const {
  if (ir == nullptr || rawSamplers == nullptr || index >= rawSamplerCount ||
      rawSamplerValues == nullptr || rawSamplers[index].toIndex() >= rawSamplerValues->size()) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  return Value<TextureExternal>::Make(ir, (*rawSamplerValues)[rawSamplers[index].toIndex()]);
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
  if (ir == nullptr || rawSamplerValues == nullptr ||
      handle.toIndex() >= rawSamplerValues->size()) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  const auto id = (*rawSamplerValues)[handle.toIndex()];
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

Value<Float4> ShaderCtx::read(Value<Texture2DRect> sampler, Value<Float2> coord) const {
  return ReadSample(ValueAccess::Id(sampler), coord, Swizzle::RGBA());
}

Value<Float4> ShaderCtx::read(Value<TextureExternal> sampler, Value<Float2> coord) const {
  return ReadSample(ValueAccess::Id(sampler), coord, Swizzle::RGBA());
}

Value<Float4> ShaderCtx::read(SamplerHandle handle, Value<Float2> coord) const {
  if (ir == nullptr || rawSamplerValues == nullptr ||
      handle.toIndex() >= rawSamplerValues->size()) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  const auto id = (*rawSamplerValues)[handle.toIndex()];
  if (id == INVALID_VALUE_ID || id >= ir->IR().values.size()) {
    ir->ReportMissing("sampler value");
    return {};
  }
  // The reader follows the sampler's registered type: a rect or external texture needs its own
  // reader, and the handle carries no type for the caller to state.
  const auto swizzle =
      programBuilder != nullptr ? programBuilder->samplerSwizzle(handle) : Swizzle::RGBA();
  return ReadSample(id, coord, swizzle);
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

Value<Float2> ShaderCtx::coord(size_t index) const {
  if (ir == nullptr || rawCoords == nullptr || index >= rawCoordCount) {
    if (ir != nullptr) {
      ir->ReportMissing("transformed coordinate");
    }
    return {};
  }
  return Value<Float2>::Make(ir, ProjectCoord2D(ir, rawCoords[index]));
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

Value<Float4> ShaderCtx::inputColorOrWhite() const {
  if (ir == nullptr) {
    return {};
  }
  return rawInput != INVALID_VALUE_ID ? Value<Float4>::Make(ir, rawInput) : one();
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

Value<Float4> ShaderCtx::readDestination(Value<Float2> coord) const {
  if (ir == nullptr || !destinationSampler.isValid()) {
    if (ir != nullptr) {
      ir->ReportMissing("destination sampler");
    }
    return {};
  }
  return read(destinationSampler, coord);
}

bool ShaderCtx::supportsFramebufferFetch() const {
  if (programBuilder == nullptr) {
    return false;
  }
  const auto* caps = programBuilder->getContext()->shaderCaps();
  return caps != nullptr && caps->frameBufferFetchSupport;
}

Value<Float4> ShaderCtx::destinationColor() const {
  if (ir == nullptr) {
    return {};
  }
  // The framebuffer fetch binds this local in the shell, so the emission mints it and marks the
  // role: a caller that reads it twice must land on the one value the shell binds.
  const auto id = ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local,
                                  CUSTOM_COLOR_OUTPUT_NAME);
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

Value<Float2> ShaderCtx::vec2(Value<Float1> x, Value<Float1> y) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float2>::Make(
      ir, ir->CreateConstruct(SLType::Float2, {ValueAccess::Id(x), ValueAccess::Id(y)}));
}

Value<Float3> ShaderCtx::vec3(Value<Float1> x, Value<Float1> y, Value<Float1> z) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float3>::Make(
      ir, ir->CreateConstruct(SLType::Float3,
                              {ValueAccess::Id(x), ValueAccess::Id(y), ValueAccess::Id(z)}));
}

Value<Float3> ShaderCtx::vec3(Value<Float2> xy, Value<Float1> z) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float3>::Make(
      ir, ir->CreateConstruct(SLType::Float3, {ValueAccess::Id(xy), ValueAccess::Id(z)}));
}

Value<Float4> ShaderCtx::vec4(Value<Float1> x, Value<Float1> y, Value<Float1> z,
                              Value<Float1> w) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(
      ir, ir->CreateConstruct(SLType::Float4, {ValueAccess::Id(x), ValueAccess::Id(y),
                                               ValueAccess::Id(z), ValueAccess::Id(w)}));
}

Value<Float4> ShaderCtx::vec4(Value<Float2> xy, Value<Float2> zw) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(
      ir, ir->CreateConstruct(SLType::Float4, {ValueAccess::Id(xy), ValueAccess::Id(zw)}));
}

Value<Float4> ShaderCtx::vec4(Value<Float3> xyz, Value<Float1> w) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(
      ir, ir->CreateConstruct(SLType::Float4, {ValueAccess::Id(xyz), ValueAccess::Id(w)}));
}

Value<Float4> ShaderCtx::vec4(Value<Float2> xy, Value<Float1> z, Value<Float1> w) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(
      ir, ir->CreateConstruct(SLType::Float4,
                              {ValueAccess::Id(xy), ValueAccess::Id(z), ValueAccess::Id(w)}));
}

void ShaderCtx::out(Value<Float4> color) const {
  if (ir == nullptr) {
    return;
  }
  // A fragment or xfer stage names its one output; a geometry stage writes its color output, which
  // the program builder minted before the emission ran.
  const auto target = rawOutput != INVALID_VALUE_ID ? rawOutput : rawColorOutput;
  if (target == INVALID_VALUE_ID) {
    ir->ReportMissing("output value");
    return;
  }
  ir->StoreOutput(target, color);
}

void ShaderCtx::outCoverage(Value<Float1> coverage) const {
  if (ir == nullptr) {
    return;
  }
  if (rawCoverageOutput == INVALID_VALUE_ID) {
    ir->ReportMissing("coverage output value");
    return;
  }
  ir->StoreOutput(rawCoverageOutput,
                  Value<Float4>::Make(ir, Splat4(ir, ValueAccess::Id(coverage))));
}

void ShaderCtx::outCoverage4(Value<Float4> coverage) const {
  if (ir == nullptr) {
    return;
  }
  if (rawCoverageOutput == INVALID_VALUE_ID) {
    ir->ReportMissing("coverage output value");
    return;
  }
  ir->StoreOutput(rawCoverageOutput, coverage);
}

void ShaderCtx::position(Value<Float4> clipSpace) const {
  if (ir == nullptr) {
    return;
  }
  // The clip-space position is a stage target, so the body never declares it: a language that keeps
  // it in its own stage output writes there, and GLSL prints this name. The spelling is the stage's,
  // not a key anything resolves by.
  const auto value =
      ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "gl_Position");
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
  const auto rtAdjust = uniform4(RTAdjustName);
  if (!position.valid() || !rtAdjust.valid()) {
    return;
  }
  // A processor without an offset passes a zero vector: the addition is exact, so the emitted math
  // stays bit-identical to the offset-free spelling.
  const auto zero = constant(0.0f);
  const auto offsetValue = offset.valid() ? offset : vec2(zero, zero);
  const auto modelView = matrix.valid() ? matrix : Value<Float3x3>::Make(ir, IdentityMatrixIR(ir));
  const auto ndc = TransformPositionOp::Emit(*this, modelView, position, offsetValue);
  const auto shifted = ndc * rtAdjust.Select<Float2>("xz") + rtAdjust.Select<Float2>("yw");
  this->position(vec4(shifted, zero, constant(1.0f)));
}

Value<Float1> ShaderCtx::varyingValue(const Varying& varying) const {
  if (ir == nullptr) {
    return {};
  }
  if (varying.type() != SLType::Float) {
    ir->MarkFailed("the varying '" + varying.name() + "' is not a float");
    return {};
  }
  return Value<Float1>::Make(ir, varying.value());
}

Value<Float2> ShaderCtx::varyingValue2(const Varying& varying) const {
  if (ir == nullptr) {
    return {};
  }
  if (varying.type() != SLType::Float2) {
    ir->MarkFailed("the varying '" + varying.name() + "' is not a vec2");
    return {};
  }
  return Value<Float2>::Make(ir, varying.value());
}

Value<Float4> ShaderCtx::varyingValue4(const Varying& varying) const {
  if (ir == nullptr) {
    return {};
  }
  if (varying.type() != SLType::Float4) {
    ir->MarkFailed("the varying '" + varying.name() + "' is not a vec4");
    return {};
  }
  return Value<Float4>::Make(ir, varying.value());
}

void ShaderCtx::toFragment() const {
  if (ir != nullptr) {
    ir->SetStage(ShaderStage::Fragment);
  }
}

size_t ShaderCtx::markStatements() const {
  return ir != nullptr ? ir->IR().statements.size() : 0;
}

bool ShaderCtx::isDefinedSince(size_t mark, ValueID value) const {
  if (ir == nullptr || value == INVALID_VALUE_ID) {
    return false;
  }
  const auto& ir = this->ir->IR();
  for (size_t index = mark; index < ir.statements.size(); ++index) {
    const auto& statement = ir.statements[index];
    if ((statement.kind == IRStatementKind::Assign ||
         statement.kind == IRStatementKind::StoreOutput) &&
        statement.dst.base == value) {
      return true;
    }
  }
  return false;
}

bool ShaderCtx::failed() const {
  return ir != nullptr && ir->Failed();
}

void ShaderCtx::fail(std::string reason) const {
  if (ir != nullptr) {
    ir->MarkFailed(std::move(reason));
  }
}

}  // namespace tgfx
