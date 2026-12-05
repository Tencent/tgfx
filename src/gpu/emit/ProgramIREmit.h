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
#include "core/utils/Log.h"
#include "gpu/VertexShaderBuilder.h"
#include "gpu/emit/OpValue.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ops/TransformPositionOp.h"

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
  return ir->CreateConstruct(SLType::Float4, {scalar, scalar, scalar, scalar});
}

/// The sum of two values of one type family.
inline ValueID Add(ProgramIRBuilder* ir, ValueID left, ValueID right) {
  return ir->CreateBinary(IRBinaryOp::Add, left, right);
}

/// The product of two values. A vector times a scalar keeps its operand order: the text backends
/// spell it `*` and SPIR-V selects OpVectorTimesScalar, so neither side is splatted.
inline ValueID Mul(ProgramIRBuilder* ir, ValueID left, ValueID right) {
  return ir->CreateBinary(IRBinaryOp::Mul, left, right);
}

/// The x and y of the fragment's framebuffer coordinate.
inline ValueID FragCoordXY(ProgramIRBuilder* ir) {
  return ir->CreateSwizzle(ir->CreateBuiltin(IRBuiltin::FragCoord), "xy");
}

/// Declares a uniform of the fragment stage under the current processor's name suffix.
inline ValueID FragmentUniform(ProgramIRBuilder* ir, const std::string& name, SLType type,
                               uint32_t count = 1) {
  return ir->AddOpUniform(name, type, ShaderStage::Fragment, count);
}

/// Declares a fragment uniform of the tag's type and returns it typed. The declaration and
/// the operator call share one spelling of the type.
template <typename Tag>
inline Value<Tag> FragmentUniform(ProgramIRBuilder* ir, const std::string& name) {
  return Value<Tag>::Make(ir, ir->AddOpUniform(name, TagTraits<Tag>::kType, ShaderStage::Fragment));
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
  return Splat4(ir, ir->CreateConstant(value));
}

/// The vec4 every component of which is the float constant, as a typed handle.
inline Value<Float4> Vec4(ProgramIRBuilder* ir, float value) {
  return Value<Float4>::Make(ir, ConstantVec4(ir, value));
}

/// The x and y of the fragment's framebuffer coordinate, as a typed handle.
inline Value<Float2> FragCoord2D(ProgramIRBuilder* ir) {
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

/// Emits the vertex position path: the model-view product and the per-instance offset come from
/// tgfxTransformPosition, the RTAdjust viewport mapping stays in the IR. The multiply-add may not
/// cross into an operator module: the module compiler contracts it differently from the SPIR-V
/// route's separate ops, which moves the Vulkan pixels.
/// Pass offsetName for the instanced-offset variant; pass an invalid matrixValue for the
/// pass-through variant (the call then takes the identity matrix, an exact multiply for it).
inline void emitPositionTransformIR(ProgramIRBuilder* ir, const std::string& positionName,
                                    SLType positionType, ValueID matrixValue,
                                    const std::string* offsetName = nullptr) {
  if (ir == nullptr) {
    return;
  }
  ValueID positionValue = ir->FindAttribute(positionName);
  if (positionValue == INVALID_VALUE_ID) {
    ir->MarkFailed("the position '" + positionName + "' is not a declared attribute");
    return;
  }
  if (positionType != SLType::Float2) {
    positionValue = ir->CreateSwizzle(positionValue, "xy");
  }
  const auto matrix = matrixValue != INVALID_VALUE_ID ? matrixValue : IdentityMatrixIR(ir);
  ValueID offset = INVALID_VALUE_ID;
  if (offsetName != nullptr) {
    offset = ir->FindAttribute(*offsetName);
    if (offset == INVALID_VALUE_ID) {
      ir->MarkFailed("the offset '" + *offsetName + "' is not a declared attribute");
      return;
    }
  }
  const auto rtAdjust = ir->FindUniform(RTAdjustName);
  if (rtAdjust == INVALID_VALUE_ID) {
    ir->MarkFailed("the RTAdjust uniform is not declared");
    return;
  }
  // A processor without an offset passes a zero vector: the addition is exact, so the emitted
  // math stays bit-identical to the offset-free spelling.
  const auto zero = ir->CreateConstant(0.0f);
  const auto offsetValue =
      offset != INVALID_VALUE_ID ? offset : ir->CreateConstruct(SLType::Float2, {zero, zero});
  const auto ndc = TransformPositionOp::Emit(ir, Value<Float3x3>::Make(ir, matrix),
                                             Value<Float2>::Make(ir, positionValue),
                                             Value<Float2>::Make(ir, offsetValue));
  const auto one = ir->CreateConstant(1.0f);
  const auto adjustXZ = ir->CreateSwizzle(rtAdjust, "xz");
  const auto adjustYW = ir->CreateSwizzle(rtAdjust, "yw");
  const auto scaled = ir->CreateBinary(IRBinaryOp::Mul, ndc.id(), adjustXZ);
  const auto shifted = ir->CreateBinary(IRBinaryOp::Add, scaled, adjustYW);
  const auto position4 = ir->CreateConstruct(SLType::Float4, {shifted, zero, one});
  const auto output =
      ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "gl_Position");
  ir->MarkStageRole(output, IRStageRole::VertexPosition);
  ir->StoreOutput(output, position4);
}

/// Emits the fragment color output: the source (a uniform or a varying name) becomes the stage's
/// output color. The caller selects the source kind; the shape is identical either way.
inline void emitOutputColorIR(ProgramIRBuilder* ir, ValueID outputValue, ValueID sourceValue) {
  if (ir == nullptr) {
    return;
  }
  if (sourceValue == INVALID_VALUE_ID) {
    ir->ReportMissing("geometry color output value");
    return;
  }
  ir->StoreOutput(outputValue, sourceValue);
}

/// Emits the fragment coverage output as vec4: a scalar source is splatted, a vec4 passes through.
inline void emitOutputCoverageIR(ProgramIRBuilder* ir, ValueID outputValue, ValueID value,
                                 bool valueIsFloat4) {
  if (ir == nullptr) {
    return;
  }
  if (value == INVALID_VALUE_ID) {
    ir->ReportMissing("geometry coverage output value");
    return;
  }
  ValueID coverage4 = value;
  if (!valueIsFloat4) {
    coverage4 = ir->CreateConstruct(SLType::Float4, {value, value, value, value});
  }
  ir->StoreOutput(outputValue, coverage4);
}


}  // namespace tgfx
