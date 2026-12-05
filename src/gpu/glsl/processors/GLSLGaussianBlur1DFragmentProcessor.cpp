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

#include "GLSLGaussianBlur1DFragmentProcessor.h"
#include <algorithm>
#include <cmath>
#include <string>
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/processors/ChildCoordTransform.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char TAP_STEP[] = "tapStep";
constexpr char TAP_RADIUS[] = "tapRadius";
constexpr char KERNEL_SLOT[] = "kernelSlot";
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

  return allocator->make<GLSLGaussianBlur1DFragmentProcessor>(std::move(processor), sigma,
                                                              direction, stepLength, maxSigma);
}

GLSLGaussianBlur1DFragmentProcessor::GLSLGaussianBlur1DFragmentProcessor(
    PlacementPtr<FragmentProcessor> processor, float sigma, GaussianBlurDirection direction,
    float stepLength, int maxSigma)
    : GaussianBlur1DFragmentProcessor(std::move(processor), sigma, direction, stepLength,
                                      maxSigma) {
}

void GLSLGaussianBlur1DFragmentProcessor::emitCode(EmitArgs& args) const {
  auto ir = args.irBuilder;

  // The normalized half-kernel weights are precomputed on the CPU and uploaded as this
  // processor's own uniform slots; the runtime loop reads them through tgfxKernelWeight. The
  // slots arrive as named vec4 values rather than an array: the modules the bytecode routes link
  // carry no array type, and the slot and lane are picked with compile-time index chains because
  // SwiftShader miscompiles a dynamic index into a std140 block array and silently reads zeros.
  const auto tapStepValue = FragmentUniform<Float2>(ir, TAP_STEP);
  const auto tapRadiusValue = FragmentUniform<IntSlot>(ir, TAP_RADIUS);
  ValueID kernelSlots[KERNEL_VEC4_COUNT] = {};
  for (int index = 0; index < KERNEL_VEC4_COUNT; ++index) {
    kernelSlots[index] =
        FragmentUniform(ir, std::string(KERNEL_SLOT) + std::to_string(index), SLType::Float4);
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
      if (sumValue != INVALID_VALUE_ID && args.outputValue != INVALID_VALUE_ID) {
        ir->StoreOutput(args.outputValue, sumValue);
        return;
      }
    }
  }
  ir->MarkFailed("the gaussian blur loop cannot express this child");
}

void GLSLGaussianBlur1DFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                    UniformData* fragmentUniformData) const {
  auto transform = GetChildCoordTransform(childProcessor(0), "GLSLGaussianBlur1DFragmentProcessor");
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
  const auto packed = packedKernel();
  for (int index = 0; index < KERNEL_VEC4_COUNT; ++index) {
    const size_t offset = static_cast<size_t>(index) * 4;
    fragmentUniformData->setData(std::string(KERNEL_SLOT) + std::to_string(index),
                                 std::array<float, 4>{packed[offset], packed[offset + 1],
                                                      packed[offset + 2], packed[offset + 3]});
  }
  fragmentUniformData->setData(TAP_STEP, std::array<float, 2>{step.x, step.y});
  fragmentUniformData->setData(TAP_RADIUS, getKernelRadius());
}
}  // namespace tgfx
