/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "RoundStrokeRectGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

RoundStrokeRectGeometryProcessor::RoundStrokeRectGeometryProcessor(
    AAType aaType, std::optional<PMColor> commonColor, std::optional<Matrix> uvMatrix)
    : GeometryProcessor(ClassID()), aaType(aaType), commonColor(commonColor), uvMatrix(uvMatrix) {
  inPosition = {"inPosition", VertexFormat::Float2};
  if (aaType == AAType::Coverage) {
    inCoverage = {"inCoverage", VertexFormat::Float};
  }
  inEllipseOffset = {"inEllipseOffset", VertexFormat::Float2};
  if (aaType == AAType::Coverage) {
    inEllipseRadii = {"inEllipseRadii", VertexFormat::Float2};
  }
  if (!uvMatrix.has_value()) {
    inUVCoord = {"inUVCoord", VertexFormat::Float2};
  }
  if (!commonColor.has_value()) {
    inColor = {"inColor", VertexFormat::UByte4Normalized};
  }
  setVertexAttributes(&inPosition, 6);
}

void RoundStrokeRectGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = aaType == AAType::Coverage ? 1 : 0;
  flags |= commonColor.has_value() ? 2 : 0;
  flags |= uvMatrix.has_value() ? 4 : 0;
  bytesKey->write(flags);
}

PlacementPtr<RoundStrokeRectGeometryProcessor> RoundStrokeRectGeometryProcessor::Make(
    BlockAllocator* allocator, AAType aaType, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix) {
  return allocator->make<RoundStrokeRectGeometryProcessor>(aaType, commonColor, uvMatrix);
}

void RoundStrokeRectGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;

  auto& uvCoordsVar = inUVCoord.empty() ? inPosition : inUVCoord;
  emitTransforms(args, args.ctx.coordAttribute(ShaderVar(uvCoordsVar)));

  Varying ellipseRadii;
  Varying coverageVar;
  if (aaType == AAType::Coverage) {
    coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
    ellipseRadii = varyingHandler->addVarying("EllipseRadii", SLType::Float2);
  }

  auto ellipseOffsets = varyingHandler->addVarying("EllipseOffsets", SLType::Float2);

  Value<Float4> colorUniformValue = {};
  Varying colorVar = {};
  if (commonColor.has_value()) {
    colorUniformValue = FFragmentParameters::declare(args.irBuilder).Color;
  } else {
    colorVar = varyingHandler->addVarying(COLOR, SLType::Float4);
  }

  // The IR route: the same varyings and the coverage call as SSA values, so the SPIR-V path
  // serves this geometry without the text emission.
  {

    auto ir = args.irBuilder;
    if (aaType == AAType::Coverage) {
      emitVaryingIR(args, coverageVar, ShaderVar(inCoverage));
      emitVaryingIR(args, ellipseRadii, ShaderVar(inEllipseRadii));
    }
    emitVaryingIR(args, ellipseOffsets, ShaderVar(inEllipseOffset));
    if (!commonColor.has_value()) {
      emitVaryingIR(args, colorVar, ShaderVar(inColor));
    }
    emitPositionIR(args, ShaderVar(inPosition));
    args.emit.toFragment();
    if (commonColor.has_value()) {
      args.emit.outColor(colorUniformValue);
    } else {
      args.emit.outColor(Value<Float4>::Make(ir, colorVar.value()));
    }
    const auto offsetsValue = Value<Float2>::Make(ir, ellipseOffsets.value());
    Value<Float2> radiiValue = {};
    Value<Float1> coverageValue = {};
    int32_t aaFlag = 0;
    if (aaType == AAType::Coverage) {
      radiiValue = Value<Float2>::Make(ir, ellipseRadii.value());
      coverageValue = Value<Float1>::Make(ir, coverageVar.value());
      aaFlag = 1;
    } else {
      const auto zero = Float(ir, 0.0f);
      radiiValue = Splat<Float2>(ir, zero);
      coverageValue = Float(ir, 1.0f);
    }
    args.emit.outCoverage(
        RoundStrokeRectCoverageOp::Emit(ir, offsetsValue, radiiValue, coverageValue, aaFlag));
  }
}

void RoundStrokeRectGeometryProcessor::setData(UniformData* vertexUniformData,
                                               UniformData* fragmentUniformData,
                                               FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix.value_or(Matrix::I()), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    FFragmentParameters params = {};
    params.Color = {commonColor->red, commonColor->green, commonColor->blue, commonColor->alpha};
    params.upload(fragmentUniformData);
  }
}

}  // namespace tgfx
