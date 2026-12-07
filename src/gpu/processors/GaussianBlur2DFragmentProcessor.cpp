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
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/ChildCoordTransform.h"
#include "gpu/processors/GaussianBlur1DFragmentProcessor.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float4, KernelX, 2), (Float4, KernelY, 2), (IntSlot, RadiusX),
                    (IntSlot, RadiusY), (Float2, StepX), (Float2, StepY), (Float2, Origin))

}  // namespace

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

  ValueID Emit(ValueID tapCoord) const {
    return processor->emitChildIR(childIndex, name, *args, INVALID_VALUE_ID, tapCoord);
  }
};

/// The gaussian blur 2D slow path: two nested runtime loops over one child evaluation. The child
/// fires once inside the double loop body (its coordinate is the tap the loops update); the
/// weights come from the caller's kernel axis uniforms, so the call is built directly rather than
/// through the generated Emit (which would declare its own slot uniforms).
ValueID emitWeightedTapLoop2D(ProgramIRBuilder* ir, ValueID radiusXValue, ValueID radiusYValue,
                              ValueID stepXValue, ValueID stepYValue, ValueID originValue,
                              ValueID kernelX0, ValueID kernelX1, ValueID kernelY0,
                              ValueID kernelY1, const TapChildEvaluator& childEvaluator) {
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
  const auto radiusXValue = p.RadiusX.id();
  const auto radiusYValue = p.RadiusY.id();
  const auto stepXValue = p.StepX.id();
  const auto stepYValue = p.StepY.id();
  const auto originValue = p.Origin.id();

  // The IR route: two nested runtime loops over one child emission, the same shape the text
  // loops had (the child fires once; the loops update its tap coordinate at runtime). The
  // kernel slots are this processor's own uniforms, so the weight calls take them as arguments.
  // The tap starts at the child's own coordinate displaced by the draw's origin offset: the
  // origin alone is a constant, so a loop based on it would sample one texel everywhere.
  if (args.transformedCoords == nullptr) {
    ir->MarkFailed("the gaussian blur 2D path has no child coordinate");
    return;
  }
  auto childCoords = args.transformedCoords->childInputs(0);
  if (childCoords.count() < 1 || childCoords[0].type() != SLType::Float2) {
    ir->MarkFailed("the gaussian blur 2D coordinate is not a vec2");
    return;
  }
  const auto childCoord = childCoords[0].value();
  const auto baseCoord = Add(ir, childCoord, originValue);
  const auto sumValue =
      emitWeightedTapLoop2D(ir, radiusXValue, radiusYValue, stepXValue, stepYValue, baseCoord,
                            p.KernelX[0].id(), p.KernelX[1].id(), p.KernelY[0].id(),
                            p.KernelY[1].id(), TapChildEvaluator{this, &args, 0, "blur2DTapChild"});
  if (sumValue != INVALID_VALUE_ID) {
    e.out(Value<Float4>::Make(ir, sumValue));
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
