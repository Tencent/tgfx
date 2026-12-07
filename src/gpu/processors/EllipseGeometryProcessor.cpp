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

#include "EllipseGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

EllipseGeometryProcessor::EllipseGeometryProcessor(int width, int height, bool stroke,
                                                   std::optional<PMColor> commonColor)
    : GeometryProcessor(ClassID()), width(width), height(height), stroke(stroke),
      commonColor(commonColor) {
  inPosition = {"inPosition", VertexFormat::Float2};
  if (!commonColor.has_value()) {
    inColor = {"inColor", VertexFormat::UByte4Normalized};
  }
  inEllipseOffset = {"inEllipseOffset", VertexFormat::Float2};
  inEllipseRadii = {"inEllipseRadii", VertexFormat::Float4};
  this->setVertexAttributes(&inPosition, 4);
}

void EllipseGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = stroke ? 1 : 0;
  flags |= commonColor.has_value() ? 2 : 0;
  bytesKey->write(flags);
}

PlacementPtr<EllipseGeometryProcessor> EllipseGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, bool stroke,
    std::optional<PMColor> commonColor) {
  return allocator->make<EllipseGeometryProcessor>(width, height, stroke, commonColor);
}

void EllipseGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  // emit attributes

  auto ellipseOffsets = varyingHandler->addVarying("EllipseOffsets", SLType::Float2);

  auto ellipseRadii = varyingHandler->addVarying("EllipseRadii", SLType::Float4);

  // setup pass through color
  ValueID colorUniformValue = INVALID_VALUE_ID;
  Varying colorVarying = {};
  if (commonColor.has_value()) {
    colorUniformValue = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);
  } else {
    colorVarying = varyingHandler->addVarying(COLOR, SLType::Float4);
  }

  // Setup position
  // emit transforms
  emitTransforms(args, varyingHandler, ShaderVar(inPosition));

  // The IR route: the same varyings and the coverage call as SSA values, so the SPIR-V path
  // serves this geometry without the text emission.
  {

    auto ir = args.irBuilder;
    emitVaryingIR(args, ellipseOffsets, ShaderVar(inEllipseOffset));
    emitVaryingIR(args, ellipseRadii, ShaderVar(inEllipseRadii));
    if (!commonColor.has_value()) {
      emitVaryingIR(args, colorVarying, ShaderVar(inColor));
    }
    emitPositionIR(args, ShaderVar(inPosition));
    args.emit.toFragment();
    if (commonColor.has_value()) {
      const auto colorValue = colorUniformValue;
      args.emit.outColor(Value<Float4>::Make(ir, colorValue));
    } else {
      const auto colorValue = colorVarying.value();
      args.emit.outColor(Value<Float4>::Make(ir, colorValue));
    }
    const auto offsetsIn = ellipseOffsets.value();
    const auto radiiIn = ellipseRadii.value();
    const auto coverageValue =
        EllipseCoverageOp::Emit(ir, Value<Float2>::Make(ir, offsetsIn),
                                Value<Float4>::Make(ir, radiiIn), stroke ? 1 : 0)
            .id();
    const auto coverage4 = ir->CreateConstruct(
        SLType::Float4, {coverageValue, coverageValue, coverageValue, coverageValue});
    args.emit.outCoverage4(Value<Float4>::Make(ir, coverage4));
  }
  // For stroked ellipses, we use the full ellipse equation (x^2/a^2 + y^2/b^2 = 1)
  // to compute both the edges because we need two separate test equations for
  // the single offset.
  // For filled ellipses we can use a unit circle equation (x^2 + y^2 = 1), and warp
  // the distance by the gradient, non-uniformly scaled by the inverse of the
  // ellipse size.

  // On medium precision devices, we scale the denominator of the distance equation
  // before taking the inverse square root to minimize the chance that we're dividing
  // by zero, then we scale the result back.

  // Fragment shader: the shared ellipse edge coverage. The stroke form rides the function's
  // runtime flag as a literal, so the driver folds the arm this draw does not use.
}

void EllipseGeometryProcessor::setData(UniformData* vertexUniformData,
                                       UniformData* fragmentUniformData,
                                       FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    fragmentUniformData->setData(
        COLOR, std::array<float, 4>{commonColor->red, commonColor->green, commonColor->blue,
                                    commonColor->alpha});
  }
}

}  // namespace tgfx
