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

int GaussianBlur1DFragmentProcessor::kernelSlotCount() const {
  // The slots the tap range can reach, the count main's AppendKernelWeight emitted.
  const int maxOffset = std::min(2 * maxSigma, MAX_KERNEL_RADIUS);
  return std::min(maxOffset / 4 + 1, KERNEL_VEC4_COUNT);
}

void GaussianBlur1DFragmentProcessor::onComputeProcessorKey(BytesKey* key) const {
  key->write(kernelSlotCount());
}

namespace {

// The vec4 slots tgfxKernelWeight declares: every parameter but the trailing offset and slot
// count. The loop below spells one slot per parameter, so the caller's table and these spellings
// must agree.
constexpr size_t TapKernelSlotCount = 17;

static_assert(Blur1DFragmentProcessor::KERNEL_VEC4_COUNT == TapKernelSlotCount,
              "the blur kernel table and tgfxKernelWeight must carry the same vec4 slot count");

// The kernel weight one tap reads: tgfxKernelWeight takes one vec4 slot per parameter, so the
// array the table declares is spelled out here and nowhere else. The slot count bounds the
// comparison chain; main emitted only that many branches per tap. The uniform array and the
// operator's parameters still carry every slot: the count only folds the chain past it.
Value<Float1> EmitKernelWeight(const ShaderCtx& ctx,
                               const std::array<Value<Float4>, TapKernelSlotCount>& slots,
                               Value<Float1> offset, int slotCount) {
  // maxSigma 10 is the only value the image filter passes, so the tap range reaches six slots. The
  // dedicated operator carries just those: it drops the generic form's slot-count guard and the
  // parameters no tap can reach, which a driver that does not inline the call still evaluates.
  if (slotCount == 6) {
    return ops::KernelWeight6(ctx, slots[0], slots[1], slots[2], slots[3], slots[4], slots[5],
                              offset);
  }
  return ops::KernelWeight(ctx, slots[0], slots[1], slots[2], slots[3], slots[4], slots[5],
                           slots[6], slots[7], slots[8], slots[9], slots[10], slots[11], slots[12],
                           slots[13], slots[14], slots[15], slots[16], offset,
                           ctx.constant(slotCount));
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
  if (sigma > static_cast<float>(maxSigma)) {
    // The kernel table and the tap loop are dimensioned for maxSigma: a wider sigma would read
    // past the slots the shader guards and silently keep the first one.
    return nullptr;
  }

  return allocator->make<GaussianBlur1DFragmentProcessor>(std::move(processor), sigma, direction,
                                                          stepLength, maxSigma);
}

Value<Float4> GaussianBlur1DFragmentProcessor::emitCode(ShaderCtx& ctx) const {

  // The normalized half-kernel weights are precomputed on the CPU and uploaded as this
  // processor's own uniform slots; the runtime loop reads them through the weight operator. The
  // slots arrive as one vec4 array the table declares, and each weight parameter reads its own
  // element with a compile-time constant: SwiftShader miscompiles a dynamic index into a std140
  // block array and silently reads zeros, so the index must never be the loop counter. The array
  // uniform itself is fine -- the weight operators take one vec4 per parameter, which is why the
  // elements are read here rather than passing the array to the operator.
  auto p = FParameters::declare(ctx);

  // The tap loop: a runtime loop over one child evaluation per tap, the same shape the text route
  // always had. The child fires once inside the loop body; its coordinate resolves through the
  // tap coordinate local the loop updates each iteration, so every sampling mode the child
  // carries (repeat, mirror, mipmap, border) applies per tap without this parent knowing about
  // it.
  const auto baseCoord = ctx.childCoord(0, 0);
  if (!baseCoord.valid()) {
    ctx.fail("the gaussian blur loop cannot express this child");
    return Value<Float4>();
  }
  const auto intZero = ctx.constant(0);

  struct AccumulateTap {
    const GaussianBlur1DFragmentProcessor& blur;
    ShaderCtx& ctx;
    decltype(p)& params;
    Value<Float2> baseCoord;
    Value<Float4> operator()(Value<Int1> i, Value<Float4> sum) const {
      // tapCoord = baseCoord + tapStep * float(i), updated inside the loop body each iteration.
      const auto offset = ctx.toFloat(i);
      const auto tapCoord = baseCoord + params.tapStep * offset;
      // The child evaluates once, at the tap coordinate; its own sampling applies per tap.
      const auto texel = blur.emitChildAt(0, ctx, tapCoord);
      const auto weight = EmitKernelWeight(ctx, params.kernelSlot, offset, blur.kernelSlotCount());
      return sum + texel * weight;
    }
  };
  return ctx.fold(intZero - p.tapRadius, p.tapRadius, ctx.zero(),
                  AccumulateTap{*this, ctx, p, baseCoord});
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
