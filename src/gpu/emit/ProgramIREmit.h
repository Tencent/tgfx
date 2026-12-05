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

#include <functional>
#include <string>
#include "GeneratedOperators.h"
#include "gpu/ShaderVar.h"
#include "gpu/VertexShaderBuilder.h"
#include "gpu/emit/OpValue.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ops/KernelWeight2Op.h"
#include "gpu/ops/KernelWeightOp.h"
#include "gpu/ops/TransformPositionOp.h"
#include "gpu/processors/Blur1DFragmentProcessor.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/GeometryProcessor.h"

namespace tgfx {

/// The shared IR emission templates: the statement shapes every processor used to copy by hand.
/// One place per template, so a change (a new uniform, a type fix) lands once instead of N times.

/// The shared entry guard of a fragment processor's emission: the input and output values must be
/// present before the body can run.
inline bool RequireInputOutput(FragmentProcessor::EmitArgs& args) {
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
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

/// The product of two values; a vector times a scalar splats the scalar first.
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
inline ValueID zeroColorIR(ProgramIRBuilder* ir) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  return ConstantVec4(ir, 0.0f);
}

/// The identity mat3 an absent gamut transform takes.
inline ValueID identityMatrixIR(ProgramIRBuilder* ir) {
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
  const auto matrix = matrixValue != INVALID_VALUE_ID ? matrixValue : identityMatrixIR(ir);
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
inline void emitOutputColorIR(GeometryProcessor::EmitArgs& args, ValueID sourceValue) {
  auto ir = args.irBuilder;
  if (ir == nullptr) {
    return;
  }
  if (sourceValue == INVALID_VALUE_ID) {
    ir->ReportMissing("geometry color output value");
    return;
  }
  ir->StoreOutput(args.colorOutput, sourceValue);
}

/// Emits the fragment coverage output as vec4: a scalar source is splatted, a vec4 passes through.
inline void emitOutputCoverageIR(GeometryProcessor::EmitArgs& args, ValueID value,
                                 bool valueIsFloat4) {
  auto ir = args.irBuilder;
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
  ir->StoreOutput(args.coverageOutput, coverage4);
}

// The weighted tap loop: the gaussian blur family's slow path, expressed as a runtime loop over
// one child evaluation. The loop body holds a single child emission (the child evaluator
// callback fires once at build time inside the loop), so the IR stays as compact as the text
// route's for loop.
/// The child evaluation a tap loop runs inside its loop body: one child emission at build time.
/// The context carries the owning processor because the child emission is a member call, and it
/// describes the child by index and debug name so both blur paths share one definition.
struct TapChildEvaluator {
  const FragmentProcessor* processor = nullptr;
  FragmentProcessor::EmitArgs* args = nullptr;
  size_t childIndex = 0;
  const char* name = nullptr;

  ValueID Emit(ValueID tapCoord) const {
    return processor->emitChildIR(childIndex, name, *args, INVALID_VALUE_ID, tapCoord);
  }
};

// The vec4 slots tgfxKernelWeight declares: every parameter but the trailing offset. The loop
// below spells one slot per parameter, so the caller's table and these spellings must agree.
inline constexpr size_t TapKernelSlotCount = 17;

static_assert(Blur1DFragmentProcessor::KERNEL_VEC4_COUNT == TapKernelSlotCount,
              "the blur kernel table and tgfxKernelWeight must carry the same vec4 slot count");

template <size_t SlotCount>
inline ValueID emitWeightedTapLoop(ProgramIRBuilder* ir, ValueID baseCoord, ValueID tapStep,
                                   ValueID radiusValue, const ValueID (&kernelSlots)[SlotCount],
                                   const TapChildEvaluator& childEvaluator) {
  static_assert(SlotCount == TapKernelSlotCount,
                "the blur tap loop passes one kernel slot per tgfxKernelWeight parameter");
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  // sum: the accumulator (a local, Load/Store semantics on both backends).
  const auto sumVar =
      ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "blurTapSum");
  const auto zero4 = ConstantVec4(ir, 0.0f);
  ir->Assign({sumVar, ""}, zero4);
  // i runs from -radius to +radius; the bound (radius uniform) is a float, the counter is int.
  const auto radiusInt = ir->CreateConvert(radiusValue, SLType::Int);
  const auto intZero = ir->CreateIntConstant(0);
  const auto intOne = ir->CreateIntConstant(1);
  const auto initValue = ir->CreateBinary(IRBinaryOp::Sub, intZero, radiusInt);
  ProgramIRBuilder::ForScope tapLoop(ir, initValue, radiusInt, intOne, "blurTapIndex");
  const auto indexValue = tapLoop.counter();
  // tapCoord = baseCoord + tapStep * float(i) — updated inside the loop body each iteration.
  const auto indexFloat = ir->CreateConvert(indexValue, SLType::Float);
  const auto scaled = ir->CreateBinary(IRBinaryOp::Mul, tapStep, indexFloat);
  const auto tapCoordValue = ir->CreateBinary(IRBinaryOp::Add, baseCoord, scaled);
  // The child evaluates once, at the tap coordinate.
  const auto childValue = childEvaluator.Emit(tapCoordValue);
  // weight: kernelWeight(i) splatted to vec4. The slots are the caller's own uniforms; the
  // offset parameter is a float, so the loop counter converts first.
  const auto weight =
      KernelWeightOp::Emit(
          ir, Value<Float4>::Make(ir, kernelSlots[0]), Value<Float4>::Make(ir, kernelSlots[1]),
          Value<Float4>::Make(ir, kernelSlots[2]), Value<Float4>::Make(ir, kernelSlots[3]),
          Value<Float4>::Make(ir, kernelSlots[4]), Value<Float4>::Make(ir, kernelSlots[5]),
          Value<Float4>::Make(ir, kernelSlots[6]), Value<Float4>::Make(ir, kernelSlots[7]),
          Value<Float4>::Make(ir, kernelSlots[8]), Value<Float4>::Make(ir, kernelSlots[9]),
          Value<Float4>::Make(ir, kernelSlots[10]), Value<Float4>::Make(ir, kernelSlots[11]),
          Value<Float4>::Make(ir, kernelSlots[12]), Value<Float4>::Make(ir, kernelSlots[13]),
          Value<Float4>::Make(ir, kernelSlots[14]), Value<Float4>::Make(ir, kernelSlots[15]),
          Value<Float4>::Make(ir, kernelSlots[16]), Value<Float1>::Make(ir, indexFloat))
          .id();
  const auto weight4 = ir->CreateConstruct(SLType::Float4, {weight, weight, weight, weight});
  const auto weighted = ir->CreateBinary(IRBinaryOp::Mul, childValue, weight4);
  const auto newSum = ir->CreateBinary(IRBinaryOp::Add, sumVar, weighted);
  ir->Assign({sumVar, ""}, newSum);
  return sumVar;
}

/// The gaussian blur 2D slow path: two nested runtime loops over one child evaluation. The child
/// fires once inside the double loop body (its coordinate is the tap the loops update); the
/// weights come from the caller's kernel axis uniforms, so the call is built directly rather than
/// through the generated Emit (which would declare its own slot uniforms).
inline ValueID emitWeightedTapLoop2D(ProgramIRBuilder* ir, ValueID radiusXValue,
                                     ValueID radiusYValue, ValueID stepXValue, ValueID stepYValue,
                                     ValueID originValue, ValueID kernelX0, ValueID kernelX1,
                                     ValueID kernelY0, ValueID kernelY1,
                                     const TapChildEvaluator& childEvaluator) {
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  const auto sumVar =
      ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "blur2DTapSum");
  const auto zero4 = ConstantVec4(ir, 0.0f);
  ir->Assign({sumVar, ""}, zero4);
  const auto intZero = ir->CreateIntConstant(0);
  const auto intOne = ir->CreateIntConstant(1);
  // The radii are int uniforms already; the counters run i in [-radius, radius] (the text loop's
  // j form plus early break folds to the same taps: out-of-range weights read as zero).
  const auto initY = ir->CreateBinary(IRBinaryOp::Sub, intZero, radiusYValue);
  ProgramIRBuilder::ForScope yLoop(ir, initY, radiusYValue, intOne, "blur2DY");
  const auto yIndex = yLoop.counter();
  const auto yFloat = ir->CreateConvert(yIndex, SLType::Float);
  const auto weightY =
      KernelWeight2Op::Emit(ir, Value<Float4>::Make(ir, kernelY0),
                            Value<Float4>::Make(ir, kernelY1), Value<Float1>::Make(ir, yFloat))
          .id();
  const auto initX = ir->CreateBinary(IRBinaryOp::Sub, intZero, radiusXValue);
  ProgramIRBuilder::ForScope xLoop(ir, initX, radiusXValue, intOne, "blur2DX");
  const auto xIndex = xLoop.counter();
  const auto xFloat = ir->CreateConvert(xIndex, SLType::Float);
  const auto weightX =
      KernelWeight2Op::Emit(ir, Value<Float4>::Make(ir, kernelX0),
                            Value<Float4>::Make(ir, kernelX1), Value<Float1>::Make(ir, xFloat))
          .id();
  // tapCoord = origin + stepX * float(x) + stepY * float(y) — updated each iteration.
  const auto xStep = ir->CreateBinary(IRBinaryOp::Mul, stepXValue, xFloat);
  const auto yStep = ir->CreateBinary(IRBinaryOp::Mul, stepYValue, yFloat);
  const auto stepped = ir->CreateBinary(IRBinaryOp::Add, xStep, yStep);
  const auto tapCoordValue = ir->CreateBinary(IRBinaryOp::Add, originValue, stepped);
  const auto childValue = childEvaluator.Emit(tapCoordValue);
  const auto weight = ir->CreateBinary(IRBinaryOp::Mul, weightX, weightY);
  const auto weight4 = ir->CreateConstruct(SLType::Float4, {weight, weight, weight, weight});
  const auto weighted = ir->CreateBinary(IRBinaryOp::Mul, childValue, weight4);
  const auto newSum = ir->CreateBinary(IRBinaryOp::Add, sumVar, weighted);
  ir->Assign({sumVar, ""}, newSum);
  return sumVar;
}

}  // namespace tgfx
