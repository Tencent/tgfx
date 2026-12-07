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
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include "GeneratedOps.gen.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/processors/Blur1DFragmentProcessor.h"
#include "gpu/processors/ChildCoordTransform.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/processors/TiledTextureEffect.h"

namespace tgfx {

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

  Value<Float4> Emit(Value<Float2> tapCoord) const {
    return processor->emitChildAt(childIndex, name, *args, tapCoord);
  }
};

// The weighted tap loop: the gaussian blur family's slow path, expressed as a runtime loop over
// one child evaluation. The loop body holds a single child emission (the child evaluator
// callback fires once at build time inside the loop), so the IR stays as compact as the text
// route's for loop.
template <size_t SlotCount>
Value<Float4> emitWeightedTapLoop(ShaderCtx& ctx, Value<Float2> baseCoord, Value<Float2> tapStep,
                                  Value<Int1> radiusValue,
                                  const std::array<Value<Float4>, SlotCount>& kernelSlots,
                                  const TapChildEvaluator& childEvaluator) {
  static_assert(SlotCount == TapKernelSlotCount,
                "the blur tap loop passes one kernel slot per tgfxKernelWeight parameter");
  if (ctx.ir == nullptr) {
    return {};
  }
  // sum: the accumulator (a local, Load/Store semantics on both backends).
  auto sum = Local<Float4>(ctx.ir, "blurTapSum");
  sum.assign(Splat<Float4>(ctx.ir, Float(ctx.ir, 0.0f)));
  // i runs from -radius to +radius; the counter is int.
  const auto intZero = Int(ctx.ir, 0);
  const auto intOne = Int(ctx.ir, 1);
  const auto initValue = intZero - radiusValue;
  ForRange tapLoop(ctx.ir, initValue, radiusValue, intOne, "blurTapIndex");
  // tapCoord = baseCoord + tapStep * float(i) — updated inside the loop body each iteration.
  const auto indexFloat = ToFloat(ctx.ir, tapLoop.counter());
  const auto scaled = tapStep * indexFloat;
  const auto tapCoordValue = baseCoord + scaled;
  // The child evaluates once, at the tap coordinate.
  const auto childValue = childEvaluator.Emit(tapCoordValue);
  // weight: kernelWeight(i) splatted to vec4. The slots are the caller's own uniforms; the
  // offset parameter is a float, so the loop counter converts first.
  const auto weight = KernelWeightOp::Emit(
      ctx, kernelSlots[0], kernelSlots[1], kernelSlots[2], kernelSlots[3], kernelSlots[4],
      kernelSlots[5], kernelSlots[6], kernelSlots[7], kernelSlots[8], kernelSlots[9],
      kernelSlots[10], kernelSlots[11], kernelSlots[12], kernelSlots[13], kernelSlots[14],
      kernelSlots[15], kernelSlots[16], indexFloat);
  const auto weight4 = Splat<Float4>(ctx.ir, weight);
  const auto weighted = childValue * weight4;
  sum.assign(sum.value() + weighted);
  return sum.value();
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
  auto& ctx = args.ctx;
  auto* ir = ctx.ir;

  // The normalized half-kernel weights are precomputed on the CPU and uploaded as this
  // processor's own uniform slots; the runtime loop reads them through tgfxKernelWeight. The slots
  // arrive as one vec4 array the table declares, and each of the 17 parameters reads its own
  // element with a compile-time constant: SwiftShader miscompiles a dynamic index into a std140
  // block array and silently reads zeros, so the index must never be the loop counter. The array
  // uniform itself is fine -- tgfxKernelWeight takes one vec4 per parameter, which is why the
  // elements are read here rather than passing the array to the operator.
  auto p = FParameters::declare(ir);

  // The tap loop: a runtime loop over one child evaluation per tap, the same shape the text route
  // always had. The child fires once inside the loop body; its coordinate resolves through the
  // tap coordinate local the loop updates each iteration, so every sampling mode the child
  // carries (repeat, mirror, mipmap, border) applies per tap without this parent knowing about
  // it.
  const auto baseCoord = childCoord2D(0, 0, args);
  if (baseCoord.valid()) {
    const auto sum = emitWeightedTapLoop(args.ctx, baseCoord, p.tapStep, p.tapRadius, p.kernelSlot,
                                         TapChildEvaluator{this, &args, 0, "blurTapChild"});
    if (sum.valid()) {
      ctx.out(sum);
      return;
    }
  }
  ctx.ir->MarkFailed("the gaussian blur loop cannot express this child");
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
