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

#include "GLSLQuadPerEdgeAAGeometryProcessor.h"
#include "gpu/ShaderBindingLayout.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char TEX_SUBSET_MATRIX[] = "texSubsetMatrix";
}  // namespace

PlacementPtr<QuadPerEdgeAAGeometryProcessor> QuadPerEdgeAAGeometryProcessor::Make(
    BlockAllocator* allocator, int width, int height, AAType aa, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix, bool hasSubset) {
  return allocator->make<GLSLQuadPerEdgeAAGeometryProcessor>(width, height, aa, commonColor,
                                                             uvMatrix, hasSubset);
}

GLSLQuadPerEdgeAAGeometryProcessor::GLSLQuadPerEdgeAAGeometryProcessor(
    int width, int height, AAType aa, std::optional<PMColor> commonColor,
    std::optional<Matrix> uvMatrix, bool hasSubset)
    : QuadPerEdgeAAGeometryProcessor(width, height, aa, commonColor, uvMatrix, hasSubset) {
}

void GLSLQuadPerEdgeAAGeometryProcessor::emitCode(EmitArgs& args) const {
  auto vertBuilder = args.vertBuilder;
  auto varyingHandler = args.varyingHandler;

  auto& uvCoordsVar = uvCoord.empty() ? position : uvCoord;
  emitTransforms(args, vertBuilder, varyingHandler, ShaderVar(uvCoordsVar));

  ValueID colorUniformValue = INVALID_VALUE_ID;
  Varying colorVar = {};
  Varying coverageVar = {};
  if (aa == AAType::Coverage) {
    coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
  }

  if (commonColor.has_value()) {
    colorUniformValue = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);
  } else {
    colorVar = varyingHandler->addVarying(COLOR, SLType::Float4);
  }

  // The IR route: the same varyings and outputs as SSA values, so the SPIR-V path serves this
  // geometry without the text emission.
  {

    auto ir = args.irBuilder;
    if (aa == AAType::Coverage) {
      emitVaryingIR(args, coverageVar, ShaderVar(coverage));
    }
    if (!commonColor.has_value()) {
      emitVaryingIR(args, colorVar, ShaderVar(color));
    }
    emitPositionIR(args, ShaderVar(position));
    ir->SetStage(ShaderStage::Fragment);
    if (aa == AAType::Coverage) {
      const auto coverageIn = coverageVar.value();
      emitOutputCoverageIR(args.irBuilder, args.coverageOutput, coverageIn, false);
    } else {
      const auto one = ir->CreateConstant(1.0f);
      emitOutputCoverageIR(args.irBuilder, args.coverageOutput, one, false);
    }
    if (commonColor.has_value()) {
      ir->StoreOutput(args.colorOutput, colorUniformValue);
    } else {
      emitOutputColorIR(args.irBuilder, args.colorOutput, colorVar.value());
    }
  }
}

void GLSLQuadPerEdgeAAGeometryProcessor::setData(UniformData* vertexUniformData,
                                                 UniformData* fragmentUniformData,
                                                 FPCoordTransformIter* transformIter) const {
  setTransformDataHelper(uvMatrix.value_or(Matrix::I()), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    fragmentUniformData->setData(
        COLOR, std::array<float, 4>{commonColor->red, commonColor->green, commonColor->blue,
                                      commonColor->alpha});
  }
}

void GLSLQuadPerEdgeAAGeometryProcessor::onSetTransformData(UniformData* uniformData,
                                                            const CoordTransform* coordTransform,
                                                            int index) const {
  if (index == 0 && !subset.empty() && uvCoord.empty()) {
    // Subset only applies to the first image in ProgramInfo.
    uniformData->setData(TEX_SUBSET_MATRIX, coordTransform->getTotalMatrix());
  }
}

static ValueID TransformSubsetCorner(ProgramIRBuilder* ir, ValueID corner, ValueID matrix,
                                     bool hasPerspective) {
  const auto one = ir->CreateConstant(1.0f);
  const auto point = ir->CreateConstruct(SLType::Float3, {corner, one});
  const auto transformed = Mul(ir, matrix, point);
  const auto xy = ir->CreateSwizzle(transformed, "xy");
  if (!hasPerspective) {
    return xy;
  }
  const auto z = ir->CreateSwizzle(transformed, "z");
  return ir->CreateBinary(IRBinaryOp::Div, xy, z);
}

void GLSLQuadPerEdgeAAGeometryProcessor::onEmitTransform(EmitArgs& args,
                                                         VertexShaderBuilder* vertexBuilder,
                                                         VaryingHandler* varyingHandler,
                                                         ValueID transformUniform,
                                                         bool hasPerspective, int index) const {
  if (index == 0 && !subset.empty()) {
    auto varying = varyingHandler->addVarying("vTexSubset", SLType::Float4, true);
    // The fallback is the transform matrix itself; only the uv-less case registers its own.
    ValueID subsetMatrixValue = transformUniform;
    if (uvCoord.empty()) {
      subsetMatrixValue =
          args.irBuilder->AddOpUniform(TEX_SUBSET_MATRIX, SLType::Float3x3, ShaderStage::Vertex);
    }
    {

      // The same corner transform the text calls spell out, so the subset varying has an IR
      // writer of its own: the IR route links the program by reading the varying back here.
      auto ir = args.irBuilder;
      const auto subsetValue = ir->FindValue(subset.name());
      if (subsetValue == INVALID_VALUE_ID) {
        ir->MarkFailed("the quad subset has no attribute value");
        return;
      }
      const auto matrix = subsetMatrixValue;
      const auto leftTop =
          TransformSubsetCorner(ir, ir->CreateSwizzle(subsetValue, "xy"), matrix, hasPerspective);
      const auto rightBottom =
          TransformSubsetCorner(ir, ir->CreateSwizzle(subsetValue, "zw"), matrix, hasPerspective);
      const auto corners = ir->CreateConstruct(SLType::Float4, {leftTop, rightBottom});
      const auto low = ir->CreateBinary(IRBinaryOp::Min, ir->CreateSwizzle(corners, "xy"),
                                        ir->CreateSwizzle(corners, "zw"));
      const auto high = ir->CreateBinary(IRBinaryOp::Max, ir->CreateSwizzle(corners, "xy"),
                                         ir->CreateSwizzle(corners, "zw"));
      const auto normalized = ir->CreateConstruct(SLType::Float4, {low, high});
      const auto varyingValue =
          ir->AddVarying({varying.name(), varying.type(), Precision::High, 0, varying.isFlat()});
      ir->StoreVarying({varyingValue, ""}, normalized);
    }
    (void)vertexBuilder;
    *args.outputSubsetValue = varying.value();
  }
}

}  // namespace tgfx
