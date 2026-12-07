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
#include "gpu/ShaderVar.h"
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
  if (ir == nullptr || samplers == nullptr || index >= samplerCount || samplerValues == nullptr ||
      samplers[index].toIndex() >= samplerValues->size()) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  return Value<Texture2D>::Make(ir, (*samplerValues)[samplers[index].toIndex()]);
}

Value<Float4> ShaderCtx::read(Value<Texture2D> sampler, Value<Float2> coord) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir, ir->CreateTextureSample(sampler.id(), coord.id(), ""));
}

Value<Float2> ShaderCtx::clampToSubsets(Value<Float2> coord, Value<Float4> strictSubset,
                                        Value<Float4> drawSubset) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float2>::Make(
      ir, ClampToSubsetsIR(ir, coord.id(), strictSubset.id(), drawSubset.id()));
}

Value<Float2> ShaderCtx::coord(size_t index) const {
  if (ir == nullptr || coords == nullptr || index >= coordCount) {
    if (ir != nullptr) {
      ir->ReportMissing("transformed coordinate");
    }
    return {};
  }
  return Value<Float2>::Make(ir, ProjectCoord2D(ir, coords[index]));
}

Value<Float2> ShaderCtx::perspCoord(size_t index) const {
  if (ir == nullptr || coords == nullptr || index >= coordCount) {
    if (ir != nullptr) {
      ir->ReportMissing("transformed coordinate");
    }
    return {};
  }
  return Value<Float2>::Make(ir, EmitPerspCoordIR(ir, coords[index]));
}

Value<Float2> ShaderCtx::coordOverride() const {
  // An optional value: a top-level processor has none, and asking for it is not a fault.
  if (ir == nullptr || coordinateOverride == INVALID_VALUE_ID) {
    return {};
  }
  return Value<Float2>::Make(ir, coordinateOverride);
}

Value<Float4> ShaderCtx::strictSubset() const {
  // An optional value: a draw that published no strict subset is not a fault.
  if (ir == nullptr || subset == INVALID_VALUE_ID) {
    return {};
  }
  return Value<Float4>::Make(ir, subset);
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
  return Value<Float2>::Make(ir, ir->CreateConstruct(SLType::Float2, {x.id(), y.id()}));
}

Value<Float3> ShaderCtx::vec3(Value<Float1> x, Value<Float1> y, Value<Float1> z) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float3>::Make(ir, ir->CreateConstruct(SLType::Float3, {x.id(), y.id(), z.id()}));
}

Value<Float3> ShaderCtx::vec3(Value<Float2> xy, Value<Float1> z) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float3>::Make(ir, ir->CreateConstruct(SLType::Float3, {xy.id(), z.id()}));
}

Value<Float4> ShaderCtx::vec4(Value<Float1> x, Value<Float1> y, Value<Float1> z,
                              Value<Float1> w) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir,
                             ir->CreateConstruct(SLType::Float4, {x.id(), y.id(), z.id(), w.id()}));
}

Value<Float4> ShaderCtx::vec4(Value<Float2> xy, Value<Float2> zw) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir, ir->CreateConstruct(SLType::Float4, {xy.id(), zw.id()}));
}

void ShaderCtx::out(Value<Float4> color) const {
  if (ir == nullptr) {
    return;
  }
  if (output == INVALID_VALUE_ID) {
    ir->ReportMissing("output value");
    return;
  }
  ir->StoreOutput(output, color);
}

void ShaderCtx::outCoverage(Value<Float1> coverage) const {
  if (ir == nullptr) {
    return;
  }
  if (coverageOutput == INVALID_VALUE_ID) {
    ir->ReportMissing("coverage output value");
    return;
  }
  ir->StoreOutput(coverageOutput, Value<Float4>::Make(ir, Splat4(ir, coverage.id())));
}

void ShaderCtx::outCoverage4(Value<Float4> coverage) const {
  if (ir == nullptr) {
    return;
  }
  if (coverageOutput == INVALID_VALUE_ID) {
    ir->ReportMissing("coverage output value");
    return;
  }
  ir->StoreOutput(coverageOutput, coverage);
}

void ShaderCtx::position(Value<Float4> clipSpace) const {
  if (ir == nullptr) {
    return;
  }
  const auto value = ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "");
  if (value == INVALID_VALUE_ID) {
    return;
  }
  ir->MarkStageRole(value, IRStageRole::VertexPosition);
  ir->StoreOutput(value, clipSpace);
}

void ShaderCtx::toFragment() const {
  if (ir != nullptr) {
    ir->SetStage(ShaderStage::Fragment);
  }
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
