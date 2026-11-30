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

#include "GLSLGaussianBlur2DFragmentProcessor.h"
#include "GeneratedProcessorUniforms.h"
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include "gpu/UniformData.h"
#include "gpu/ir/ProgramIREmit.h"

namespace tgfx {

PlacementPtr<FragmentProcessor> GaussianBlur2DFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> processor, float sigmaX,
    float sigmaY, const Point& origin) {
  if (!processor || !std::isfinite(sigmaX) || !std::isfinite(sigmaY) || sigmaX < 0.0f ||
      sigmaY < 0.0f || (sigmaX <= 0.0f && sigmaY <= 0.0f) || sigmaX > MAX_SIGMA ||
      sigmaY > MAX_SIGMA) {
    return nullptr;
  }
  return allocator->make<GLSLGaussianBlur2DFragmentProcessor>(std::move(processor), sigmaX, sigmaY,
                                                              origin);
}

GLSLGaussianBlur2DFragmentProcessor::GLSLGaussianBlur2DFragmentProcessor(
    PlacementPtr<FragmentProcessor> processor, float sigmaX, float sigmaY, const Point& origin)
    : GaussianBlur2DFragmentProcessor(std::move(processor), sigmaX, sigmaY, origin) {
}

void GLSLGaussianBlur2DFragmentProcessor::emitCode(EmitArgs& args) const {
  GaussianBlur2DUniformIds uniformIds = {};
  if (args.irBuilder != nullptr) {
    uniformIds = GaussianBlur2DDeclare::All(args.irBuilder);
  }

  // The IR route: two nested runtime loops over one child emission, the same shape the text
  // loops had (the child fires once; the loops update its tap coordinate at runtime). The
  // kernel slots are this processor's own uniforms, so the weight calls take them as arguments.
  if (args.irBuilder != nullptr) {
    auto ir = args.irBuilder;
    const auto radiusXValue = uniformIds.RadiusX;
    const auto radiusYValue = uniformIds.RadiusY;
    const auto stepXValue = uniformIds.StepX;
    const auto stepYValue = uniformIds.StepY;
    const auto originValue = uniformIds.Origin;
    auto slot = [&](ValueID array, int index) {
      return ir->ArrayElementValue(array, static_cast<uint32_t>(index), SLType::Float4);
    };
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
    const auto childCoord = ir->InternValue(childCoords[0].name(), SLType::Float2, Precision::High,
                                            IRValueKind::Varying);
    const auto baseCoord =
        ir->CreateBinary(IRBinaryOp::Add, SLType::Float2, childCoord, originValue);
    const auto sumValue = emitWeightedTapLoop2D(
        ir, radiusXValue, radiusYValue, stepXValue, stepYValue, baseCoord,
        slot(uniformIds.KernelX, 0), slot(uniformIds.KernelX, 1),
        slot(uniformIds.KernelY, 0), slot(uniformIds.KernelY, 1),
        [&](ValueID /*tapCoordValue*/, const std::string& tapCoordName) -> ValueID {
          std::string childName = "blur2DTapChild";
          return emitChildIR(
              0, "", &childName, args, INVALID_VALUE_ID,
              [&tapCoordName](std::string_view) -> std::string { return tapCoordName; });
        });
    if (sumValue != INVALID_VALUE_ID && args.outputValue != INVALID_VALUE_ID) {
      ir->StoreOutput(args.outputValue, sumValue);
      return;
    }
    ir->MarkFailed("the gaussian blur 2D path cannot express this child");
    return;
  }
}

void GLSLGaussianBlur2DFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                    UniformData* fragmentUniformData) const {
  auto processor = childProcessor(0);
  DEBUG_ASSERT(processor->numCoordTransforms() == 1);
  // Steps and origin are given in target pixels; the child samples in its own coordinate space.
  auto matrix = processor->coordTransform(0)->getTotalMatrix();
  Point points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, origin};
  matrix.mapPoints(points, 4);
  GaussianBlur2DFragmentUniforms uniforms = {};
  const auto stepX = points[1] - points[0];
  const auto stepY = points[2] - points[0];
  const auto origin = points[3] - points[0];
  uniforms.StepX = {stepX.x, stepX.y};
  uniforms.StepY = {stepY.x, stepY.y};
  uniforms.Origin = {origin.x, origin.y};
  memcpy(uniforms.KernelX.data(), kernelX.data(), static_cast<size_t>(radiusX + 1) * sizeof(float));
  memcpy(uniforms.KernelY.data(), kernelY.data(), static_cast<size_t>(radiusY + 1) * sizeof(float));
  uniforms.RadiusX = radiusX;
  uniforms.RadiusY = radiusY;
  uniforms.upload(fragmentUniformData);
}
}  // namespace tgfx
