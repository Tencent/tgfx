///////////////////////////////////////////////////////////////////////////////////////////////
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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/emit/FPEmit.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {

Value<Float4> FPEmit::one() const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir, ConstantVec4(ir, 1.0f));
}

Value<Float4> FPEmit::zero() const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir, ZeroColorIR(ir));
}

Value<Float4> FPEmit::inputOrWhite() const {
  if (ir == nullptr) {
    return {};
  }
  if (input_ != INVALID_VALUE_ID) {
    return Value<Float4>::Make(ir, input_);
  }
  return one();
}

Value<Float2> FPEmit::coord(size_t index) const {
  if (ir == nullptr || coords_ == nullptr || index >= coordCount_) {
    if (ir != nullptr) {
      ir->ReportMissing("transformed coordinate");
    }
    return {};
  }
  return Value<Float2>::Make(ir, ProjectCoord2D(ir, coords_[index]));
}

Value<Float2> FPEmit::perspCoord(size_t index) const {
  if (ir == nullptr || coords_ == nullptr || index >= coordCount_) {
    if (ir != nullptr) {
      ir->ReportMissing("transformed coordinate");
    }
    return {};
  }
  return Value<Float2>::Make(ir, EmitPerspCoordIR(ir, coords_[index]));
}

Value<Float2> FPEmit::coordOverride() const {
  // An optional value: a top-level processor has none, and asking for it is not a fault.
  if (ir == nullptr || coordinateOverride_ == INVALID_VALUE_ID) {
    return {};
  }
  return Value<Float2>::Make(ir, coordinateOverride_);
}

Value<Float4> FPEmit::strictSubset() const {
  // An optional value: a draw that published no strict subset is not a fault.
  if (ir == nullptr || subset_ == INVALID_VALUE_ID) {
    return {};
  }
  return Value<Float4>::Make(ir, subset_);
}

Value<Texture2D> FPEmit::sampler(size_t index) const {
  if (ir == nullptr || samplers_ == nullptr || index >= samplerCount_ ||
      samplerValues_ == nullptr || samplers_[index].toIndex() >= samplerValues_->size()) {
    if (ir != nullptr) {
      ir->ReportMissing("sampler value");
    }
    return {};
  }
  return Value<Texture2D>::Make(ir, (*samplerValues_)[samplers_[index].toIndex()]);
}

Value<Float4> FPEmit::input() const {
  if (ir == nullptr || input_ == INVALID_VALUE_ID) {
    if (ir != nullptr) {
      ir->ReportMissing("input value");
    }
    return {};
  }
  return Value<Float4>::Make(ir, input_);
}

Value<Float2> FPEmit::fragCoord() const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float2>::Make(ir, FragCoordXY(ir));
}

Value<Float2> FPEmit::vec2(Value<Float1> x, Value<Float1> y) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float2>::Make(ir, ir->CreateConstruct(SLType::Float2, {x.id(), y.id()}));
}

Value<Float3> FPEmit::vec3(Value<Float1> x, Value<Float1> y, Value<Float1> z) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float3>::Make(ir, ir->CreateConstruct(SLType::Float3, {x.id(), y.id(), z.id()}));
}

Value<Float4> FPEmit::vec4(Value<Float1> x, Value<Float1> y, Value<Float1> z,
                           Value<Float1> w) const {
  if (ir == nullptr) {
    return {};
  }
  return Value<Float4>::Make(ir,
                             ir->CreateConstruct(SLType::Float4, {x.id(), y.id(), z.id(), w.id()}));
}

void FPEmit::out(Value<Float4> color) {
  if (ir == nullptr) {
    return;
  }
  if (output_ == INVALID_VALUE_ID) {
    ir->ReportMissing("output value");
    return;
  }
  ir->StoreOutput(output_, color);
}

void FPEmit::setCoordinateOverride(ValueID override) {
  coordinateOverride_ = override;
}

}  // namespace tgfx
