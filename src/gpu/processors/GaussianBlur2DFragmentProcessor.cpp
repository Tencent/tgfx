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

#include "GaussianBlur2DFragmentProcessor.h"
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include "GeneratedOps.gen.h"
#include "gpu/UniformData.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/processors/ChildCoordTransform.h"
#include "gpu/processors/GaussianBlur1DFragmentProcessor.h"

namespace tgfx {

GaussianBlur2DFragmentProcessor::GaussianBlur2DFragmentProcessor(
    PlacementPtr<FragmentProcessor> processor, float sigmaX, float sigmaY, const Point& origin)
    : FragmentProcessor(ClassID()), origin(origin) {
  registerChildProcessor(std::move(processor));
  // The same half-kernels as the separable blur, so the product weights sum to one as well.
  radiusX = GaussianBlur1DFragmentProcessor::ComputeHalfKernel(sigmaX, kernelX.data(), MAX_RADIUS);
  radiusY = GaussianBlur1DFragmentProcessor::ComputeHalfKernel(sigmaY, kernelY.data(), MAX_RADIUS);
}

namespace {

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

/// The gaussian blur 2D slow path: two nested runtime loops over one child evaluation. The child
/// fires once inside the double loop body (its coordinate is the tap the loops update); the
/// weights come from the caller's kernel axis uniforms, so the call is built directly rather than
/// through the generated Emit (which would declare its own slot uniforms).
Value<Float4> emitWeightedTapLoop2D(ProgramIRBuilder* ir, Value<Int1> radiusX,
                                    Value<Int1> radiusY, Value<Float2> stepX, Value<Float2> stepY,
                                    Value<Float2> origin,
                                    const std::array<Value<Float4>, 2>& kernelX,
                                    const std::array<Value<Float4>, 2>& kernelY,
                                    const TapChildEvaluator& childEvaluator) {
  if (ir == nullptr) {
    return {};
  }
  auto sum = Local<Float4>(ir, "blur2DTapSum");
  sum.assign(Splat<Float4>(ir, Float(ir, 0.0f)));
  const auto intZero = Int(ir, 0);
  const auto intOne = Int(ir, 1);
  // The radii are int uniforms already; the counters run i in [-radius, radius] (the text loop's
  // j form plus early break folds to the same taps: out-of-range weights read as zero).
  const auto initY = intZero - radiusY;
  ForRange yLoop(ir, initY, radiusY, intOne, "blur2DY");
  const auto yFloat = ToFloat(ir, yLoop.counter());
  const auto weightY = KernelWeight2Op::Emit(ir, kernelY[0], kernelY[1], yFloat);
  const auto initX = intZero - radiusX;
  ForRange xLoop(ir, initX, radiusX, intOne, "blur2DX");
  const auto xFloat = ToFloat(ir, xLoop.counter());
  const auto weightX = KernelWeight2Op::Emit(ir, kernelX[0], kernelX[1], xFloat);
  // tapCoord = origin + stepX * float(x) + stepY * float(y) — updated each iteration.
  const auto xStep = stepX * xFloat;
  const auto yStep = stepY * yFloat;
  const auto stepped = xStep + yStep;
  const auto tapCoordValue = origin + stepped;
  const auto childValue = childEvaluator.Emit(tapCoordValue);
  const auto weight = weightX * weightY;
  const auto weight4 = Splat<Float4>(ir, weight);
  const auto weighted = childValue * weight4;
  sum.assign(sum.value() + weighted);
  return sum.value();
}

}  // namespace

PlacementPtr<FragmentProcessor> GaussianBlur2DFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> processor, float sigmaX,
    float sigmaY, const Point& origin) {
  if (!processor || !std::isfinite(sigmaX) || !std::isfinite(sigmaY) || sigmaX < 0.0f ||
      sigmaY < 0.0f || (sigmaX <= 0.0f && sigmaY <= 0.0f) || sigmaX > MAX_SIGMA ||
      sigmaY > MAX_SIGMA) {
    return nullptr;
  }
  return allocator->make<GaussianBlur2DFragmentProcessor>(std::move(processor), sigmaX, sigmaY,
                                                          origin);
}

void GaussianBlur2DFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  // The kernel slots, radii, steps and origin are this processor's own per-draw constants; the
  // table registers them in the block order the hand-written registration used.
  auto p = FParameters::declare(ir);

  // The IR route: two nested runtime loops over one child emission, the same shape the text
  // loops had (the child fires once; the loops update its tap coordinate at runtime). The
  // kernel slots are this processor's own uniforms, so the weight calls take them as arguments.
  // The tap starts at the child's own coordinate displaced by the draw's origin offset: the
  // origin alone is a constant, so a loop based on it would sample one texel everywhere.
  const auto childCoord = childCoord2D(0, 0, args);
  if (childCoord.id() == INVALID_VALUE_ID) {
    return;
  }
  const auto baseCoord = childCoord + p.Origin;
  const auto sum =
      emitWeightedTapLoop2D(ir, p.RadiusX, p.RadiusY, p.StepX, p.StepY, baseCoord, p.KernelX,
                            p.KernelY, TapChildEvaluator{this, &args, 0, "blur2DTapChild"});
  if (sum.id() != INVALID_VALUE_ID) {
    e.out(sum);
    return;
  }
  ir->MarkFailed("the gaussian blur 2D path cannot express this child");
}

void GaussianBlur2DFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                UniformData* fragmentUniformData) const {
  auto transform = GetChildCoordTransform(childProcessor(0), "GaussianBlur2DFragmentProcessor");
  if (transform == nullptr) {
    return;
  }
  // Steps and origin are given in target pixels; the child samples in its own coordinate space.
  auto matrix = transform->getTotalMatrix();
  Point points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, origin};
  matrix.mapPoints(points, 4);
  const auto stepX = points[1] - points[0];
  const auto stepY = points[2] - points[0];
  const auto originPoint = points[3] - points[0];
  std::array<float, 8> kernelXValues = {};
  std::array<float, 8> kernelYValues = {};
  memcpy(kernelXValues.data(), kernelX.data(), static_cast<size_t>(radiusX + 1) * sizeof(float));
  memcpy(kernelYValues.data(), kernelY.data(), static_cast<size_t>(radiusY + 1) * sizeof(float));
  FParameters p = {};
  p.KernelX = kernelXValues;
  p.KernelY = kernelYValues;
  p.RadiusX = radiusX;
  p.RadiusY = radiusY;
  p.StepX = {stepX.x, stepX.y};
  p.StepY = {stepY.x, stepY.y};
  p.Origin = {originPoint.x, originPoint.y};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
