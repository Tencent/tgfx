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

Value<Float4> GaussianBlur2DFragmentProcessor::emitCode(ShaderCtx& ctx) const {
  // The kernel slots, radii, steps and origin are this processor's own per-draw constants; the
  // table registers them in the block order the hand-written registration used.
  auto p = FParameters::declare(ctx);

  // The tap starts at the child's own coordinate displaced by the draw's origin offset: the origin
  // alone is a constant, so a loop based on it would sample one texel everywhere.
  const auto childCoord = ctx.childCoord(0, 0);
  if (!childCoord.valid()) {
    ctx.fail("the two dimensional blur cannot express this child");
    return Value<Float4>();
  }
  const auto baseCoord = childCoord + p.Origin;
  const auto intZero = ctx.constant(0);

  // The radii are int uniforms already; the counters run i in [-radius, radius] (the text loop's
  // j form plus early break folds to the same taps: out-of-range weights read as zero).
  const auto initY = intZero - p.RadiusY;
  struct AccumulateRow {
    const GaussianBlur2DFragmentProcessor& blur;
    ShaderCtx& ctx;
    decltype(p)& params;
    Value<Float2> baseCoord;
    Value<Int1> intZero;

    struct AccumulateTap {
      const AccumulateRow& row;
      Value<Float1> yFloat;
      Value<Float1> weightY;
      Value<Float4> operator()(Value<Int1> x, Value<Float4> rowSum) const {
        auto& ctx = row.ctx;
        auto& params = row.params;
        const auto xFloat = ctx.toFloat(x);
        const auto weightX = ops::KernelWeight2(ctx, params.KernelX[0], params.KernelX[1], xFloat);
        // tapCoord = baseCoord + stepX * float(x) + stepY * float(y). The two steps are added onto the
        // base one at a time: baseCoord + (xStep + yStep) is the same value in real arithmetic but
        // rounds differently, and the text route spelled the left-associated form.
        const auto xStep = params.StepX * xFloat;
        const auto yStep = params.StepY * yFloat;
        const auto tapCoord = (row.baseCoord + xStep) + yStep;
        const auto texel = row.blur.emitChildAt(0, ctx, tapCoord);
        const auto weight = weightX * weightY;
        return rowSum + texel * weight;
      }
    };

    Value<Float4> operator()(Value<Int1> y, Value<Float4> sum) const {
      const auto yFloat = ctx.toFloat(y);
      const auto weightY = ops::KernelWeight2(ctx, params.KernelY[0], params.KernelY[1], yFloat);
      const auto initX = intZero - params.RadiusX;
      return ctx.fold(initX, params.RadiusX, sum, AccumulateTap{*this, yFloat, weightY});
    }
  };
  return ctx.fold(initY, p.RadiusY, ctx.zero(), AccumulateRow{*this, ctx, p, baseCoord, intZero});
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
