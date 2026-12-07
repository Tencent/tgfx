/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "GaussianBlur1DFragmentProcessor.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include "GeneratedOps.gen.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/Blur1DFragmentProcessor.h"
#include "gpu/processors/ChildCoordTransform.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/processors/TiledTextureEffect.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float2, tapStep), (IntSlot, tapRadius),
                    (Float4, kernelSlot, Blur1DFragmentProcessor::KERNEL_VEC4_COUNT))

}  // namespace

GaussianBlur1DFragmentProcessor::GaussianBlur1DFragmentProcessor(
    PlacementPtr<FragmentProcessor> processor, float sigma, GaussianBlurDirection direction,
    float stepLength, int maxSigma)
    : Blur1DFragmentProcessor(ClassID()), direction(direction), stepLength(stepLength),
      maxSigma(maxSigma) {
  registerChildProcessor(std::move(processor));
  computeKernel(sigma);
}

int GaussianBlur1DFragmentProcessor::ComputeHalfKernel(float sigma, float* weights, int maxRadius) {
  auto radius = static_cast<int>(ceil(2.0f * std::max(sigma, 0.0f)));
  // Clamp by the table capacity so the total number of samples (2 * radius + 1) always fits.
  radius = std::min(radius, maxRadius);
  // Guard against a zero denominator: the product 2 * sigma * sigma can underflow to zero even
  // when sigma itself is a valid positive float, in which case the kernel degenerates to a single
  // center sample, which means no blurring.
  const float denominator = std::max(2.0f * sigma * sigma, std::numeric_limits<float>::min());
  float total = 0.0f;
  for (int i = 0; i <= radius; ++i) {
    const float weight = exp(-static_cast<float>(i * i) / denominator);
    weights[i] = weight;
    // The kernel is symmetric, so each off-center weight contributes twice to the total.
    total += (i == 0) ? weight : 2.0f * weight;
  }
  for (int i = 0; i <= radius; ++i) {
    weights[i] /= total;
  }
  return radius;
}

void GaussianBlur1DFragmentProcessor::computeKernel(float sigma) {
  // Make() guarantees in debug builds that sigma is finite, positive, and not greater than
  // maxSigma, so no clamping is needed here. In release builds the DEBUG_ASSERT is compiled out
  // and the same contract is upheld by the only call site, GaussianBlurImageFilter, which clamps
  // sigma before construction. The radius clamp is a defensive guard for the kernel table
  // capacity that never triggers while the contract holds.
  kernelRadius = ComputeHalfKernel(sigma, kernel.data(), MAX_KERNEL_RADIUS);
}

void GaussianBlur1DFragmentProcessor::onComputeProcessorKey(BytesKey* key) const {
  key->write(maxSigma);
}

namespace {

// The vec4 slots tgfxKernelWeight declares: every parameter but the trailing offset. The loop
// below spells one slot per parameter, so the caller's table and these spellings must agree.
constexpr size_t TapKernelSlotCount = 17;

static_assert(Blur1DFragmentProcessor::KERNEL_VEC4_COUNT == TapKernelSlotCount,
              "the blur kernel table and tgfxKernelWeight must carry the same vec4 slot count");

// The child evaluation the tap loop runs inside its loop body: one child emission at build time.
struct TapChildEvaluator {
  const FragmentProcessor* processor = nullptr;
  FragmentProcessor::EmitArgs* args = nullptr;
  size_t childIndex = 0;
  const char* name = nullptr;

  ValueID Emit(ValueID tapCoord) const {
    return processor->emitChildIR(childIndex, name, *args, INVALID_VALUE_ID, tapCoord);
  }
};

// The weighted tap loop: the gaussian blur family's slow path, expressed as a runtime loop over
// one child evaluation. The loop body holds a single child emission (the child evaluator
// callback fires once at build time inside the loop), so the IR stays as compact as the text
// route's for loop.
template <size_t SlotCount>
ValueID emitWeightedTapLoop(ProgramIRBuilder* ir, ValueID baseCoord, ValueID tapStep,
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
}  // namespace

// Returns the shader expression for sampling the child at a coord offset by the gaussian kernel.
// "offset" is a shader variable declared in the emitted code and "i" is the loop index.
// Emits the code that reads the half-kernel weight for the current loop offset into a "weight"
// variable. The slot and the lane inside it are picked with chains of compile-time indices rather
// than indexing the uniform array with abs(i) directly: SwiftShader miscompiles a dynamic index
// into a std140 uniform block array and silently reads zeros, which drops the blur.
PlacementPtr<FragmentProcessor> GaussianBlur1DFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> processor, float sigma,
    GaussianBlurDirection direction, float stepLength, int maxSigma) {
  if (!processor) {
    return nullptr;
  }
  if (maxSigma < 0) {
    return nullptr;
  }
  if (sigma <= 0 || stepLength <= 0 || !std::isfinite(sigma)) {
    return processor;
  }
  // The kernel table and the shader loop bound are dimensioned for maxSigma and sigma, so the
  // caller must respect both limits. Clamping here would silently mask contract violations.
  DEBUG_ASSERT(maxSigma <= MAX_KERNEL_RADIUS / 2);
  DEBUG_ASSERT(sigma <= static_cast<float>(maxSigma));

  return allocator->make<GaussianBlur1DFragmentProcessor>(std::move(processor), sigma, direction,
                                                          stepLength, maxSigma);
}

void GaussianBlur1DFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;

  // The normalized half-kernel weights are precomputed on the CPU and uploaded as this
  // processor's own uniform slots; the runtime loop reads them through tgfxKernelWeight. The slots
  // arrive as one vec4 array the table declares, and each of the 17 parameters reads its own
  // element with a compile-time constant: SwiftShader miscompiles a dynamic index into a std140
  // block array and silently reads zeros, so the index must never be the loop counter. The array
  // uniform itself is fine -- tgfxKernelWeight takes one vec4 per parameter, which is why the
  // elements are read here rather than passing the array to the operator.
  auto p = FParameters::declare(ir);
  const auto tapStepValue = p.tapStep;
  const auto tapRadiusValue = p.tapRadius;
  ValueID kernelSlots[KERNEL_VEC4_COUNT] = {};
  for (int index = 0; index < KERNEL_VEC4_COUNT; ++index) {
    kernelSlots[index] = p.kernelSlot[static_cast<size_t>(index)].id();
  }

  // The tap loop: a runtime loop over one child evaluation per tap, the same shape the text route
  // always had. The child fires once inside the loop body; its coordinate resolves through the
  // tap coordinate local the loop updates each iteration, so every sampling mode the child
  // carries (repeat, mirror, mipmap, border) applies per tap without this parent knowing about
  // it.
  if (args.transformedCoords != nullptr) {
    auto childCoords = args.transformedCoords->childInputs(0);
    if (childCoords.count() >= 1 && childCoords[0].type() == SLType::Float2) {
      const auto baseCoord = childCoords[0].value();
      const auto sumValue =
          emitWeightedTapLoop(ir, baseCoord, tapStepValue.id(), tapRadiusValue.id(), kernelSlots,
                              TapChildEvaluator{this, &args, 0, "blurTapChild"});
      if (sumValue != INVALID_VALUE_ID) {
        e.out(Value<Float4>::Make(ir, sumValue));
        return;
      }
    }
  }
  ir->MarkFailed("the gaussian blur loop cannot express this child");
}

void GaussianBlur1DFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                UniformData* fragmentUniformData) const {
  auto transform = GetChildCoordTransform(childProcessor(0), "GaussianBlur1DFragmentProcessor");
  if (transform == nullptr) {
    return;
  }
  Point stepVectors[] = {{0, 0}, {stepLength, 0}};
  if (direction == GaussianBlurDirection::Vertical) {
    stepVectors[1] = {0, stepLength};
  }
  auto matrix = transform->getTotalMatrix();
  matrix.mapPoints(stepVectors, 2);
  Point step = stepVectors[1] - stepVectors[0];

  // The kernel slots the shared weight function reads, plus the step and radius.
  FParameters p = {};
  p.kernelSlot = packedKernel();
  p.tapStep = {step.x, step.y};
  p.tapRadius = getKernelRadius();
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
