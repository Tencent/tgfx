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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include "GeneratedOps.gen.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/OpValue.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

/// The shared IR emission templates: the statement shapes every processor used to copy by hand.
/// One place per template, so a change (a new uniform, a type fix) lands once instead of N times.

/// The IR-side view of one emission: the builder and the input/output values a processor must have
/// before its body runs. The text builder and the program builder are absent on purpose, so a
/// template that only produces IR does not need the emission arguments of a processor class.
struct IRInputs {
  ProgramIRBuilder* ir = nullptr;
  ValueID input = INVALID_VALUE_ID;
  ValueID output = INVALID_VALUE_ID;
};

/// The IR view of an emission's arguments: any type carrying the three fields works, so the
/// templates here never need a processor's argument class.
template <typename Args>
inline IRInputs InputsOf(const Args& args) {
  return {args.irBuilder, args.inputValue, args.outputValue};
}

/// The shared entry guard of a fragment processor's emission: the input and output values must be
/// present before the body can run.
inline bool RequireInputOutput(const IRInputs& inputs) {
  if (inputs.ir == nullptr) {
    LOGE("the emission has no IR builder");
    return false;
  }
  if (inputs.input == INVALID_VALUE_ID || inputs.output == INVALID_VALUE_ID) {
    inputs.ir->ReportMissing("input or output value");
    return false;
  }
  return true;
}

/// A vec4 with the scalar in every component.
inline ValueID Splat4(ProgramIRBuilder* ir, ValueID scalar) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ir->CreateConstruct(SLType::Float4, {scalar, scalar, scalar, scalar});
}

/// The sum of two values of one type family.
inline ValueID Add(ProgramIRBuilder* ir, ValueID left, ValueID right) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ir->CreateBinary(IRBinaryOp::Add, left, right);
}

/// The product of two values. A vector times a scalar keeps its operand order: the text backends
/// spell it `*` and SPIR-V selects OpVectorTimesScalar, so neither side is splatted.
inline ValueID Mul(ProgramIRBuilder* ir, ValueID left, ValueID right) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ir->CreateBinary(IRBinaryOp::Mul, left, right);
}

/// The x and y of the fragment's framebuffer coordinate.
inline ValueID FragCoordXY(ProgramIRBuilder* ir) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ir->CreateSwizzle(ir->CreateBuiltin(IRBuiltin::FragCoord), "xy");
}

/// The 2D coordinate at one coord transform: a Float3 (perspective) varying divides xy/zz, a
/// Float2 varying passes through. The one place the affine/perspective decision lives for every
/// operator that consumes 2D coordinates.
inline ValueID ProjectCoord2D(ProgramIRBuilder* ir, const CoordValue& coord) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  const auto id = coord.value();
  if (id == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  if (coord.coordType != SLType::Float3) {
    return id;
  }
  const auto xy = ir->CreateSwizzle(id, "xy");
  const auto zz = ir->CreateSwizzle(id, "zz");
  return ir->CreateBinary(IRBinaryOp::Div, xy, zz);
}

/// The vec4 every component of which is the float constant.
inline ValueID ConstantVec4(ProgramIRBuilder* ir, float value) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return Splat4(ir, ir->CreateConstant(value));
}

/// The x and y of the fragment's framebuffer coordinate, as a typed handle.
inline Value<Float2> FragCoord2D(ProgramIRBuilder* ir) {
  if (ir == nullptr) {
    return Value<Float2>();
  }
  return Value<Float2>::Make(ir, FragCoordXY(ir));
}

/// The zero vec4 an absent optional operator argument takes.
inline ValueID ZeroColorIR(ProgramIRBuilder* ir) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ConstantVec4(ir, 0.0f);
}

/// The identity mat3 an absent gamut transform takes.
inline ValueID IdentityMatrixIR(ProgramIRBuilder* ir) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  const auto zero = ir->CreateConstant(0.0f);
  const auto one = ir->CreateConstant(1.0f);
  return ir->CreateConstruct(SLType::Float3x3, {one, zero, zero, zero, one, zero, zero, zero, one});
}

}  // namespace tgfx
