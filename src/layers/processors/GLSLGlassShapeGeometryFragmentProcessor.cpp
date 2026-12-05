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

#include "GLSLGlassShapeGeometryFragmentProcessor.h"
#include <cmath>
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/GlassSDFRoundedOp.h"
#include "gpu/ops/GlassSFDEllipseOp.h"
#include "gpu/ops/GlassUDFGeometryOp.h"

namespace tgfx {
namespace {}  // namespace

PlacementPtr<GlassSDFGeometryFragmentProcessor> GlassSDFGeometryFragmentProcessor::Make(
    BlockAllocator* allocator, GlassShapeType shapeType, const GlassSDFGeometryParams& params) {
  if (allocator == nullptr || shapeType == GlassShapeType::AlphaMask) {
    return nullptr;
  }
  return allocator->make<GLSLGlassSDFGeometryFragmentProcessor>(shapeType, params);
}

GLSLGlassSDFGeometryFragmentProcessor::GLSLGlassSDFGeometryFragmentProcessor(
    GlassShapeType shapeType, const GlassSDFGeometryParams& params)
    : GlassSDFGeometryFragmentProcessor(shapeType, params) {
}

void GLSLGlassSDFGeometryFragmentProcessor::emitCode(EmitArgs& args) const {
  // The IR route is the only route: the whole shape computation (SDF, edge band, offset
  // distance, corner compensation, direction blend) lives in the two shared functions, and the
  // compile-time shape choice picks the one this draw uses.
  if (!RequireInputOutput(InputsOf(args))) {
    return;
  }
  auto ir = args.irBuilder;
  const auto shapeP0 = FragmentUniform<Float4>(ir, GlassSDFRoundedOp::GlassShapeP0);
  const auto shapeP1 = FragmentUniform<Float4>(ir, GlassSDFRoundedOp::GlassShapeP1);
  const auto lightDir = FragmentUniform<Float2>(ir, GlassSDFRoundedOp::GlassLightDir);
  const auto inputValue = Value<Float4>::Make(ir, args.inputValue);
  const auto edgeOn = params.enableEdgeLighting ? 1 : 0;
  if (shapeType == GlassShapeType::RoundedRect) {
    ir->StoreOutput(
        args.outputValue,
        GlassSDFRoundedOp::Emit(ir, inputValue, shapeP0, shapeP1, lightDir, edgeOn).id());
  } else {
    ir->StoreOutput(
        args.outputValue,
        GlassSFDEllipseOp::Emit(ir, inputValue, shapeP0, shapeP1, lightDir, edgeOn).id());
  }
}

void GLSLGlassSDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(
      GlassSDFRoundedOp::GlassShapeP0,
      std::array<float, 4>{params.halfW, params.halfH, params.cornerRadius, params.glassThickness});
  fragmentUniformData->setData(
      GlassSDFRoundedOp::GlassShapeP1,
      std::array<float, 4>{params.refractionFactor, params.splay, params.glassThickness,
                           params.edgeBandLayerPixels});
  float angle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  fragmentUniformData->setData(GlassSDFRoundedOp::GlassLightDir,
                               std::array<float, 2>{std::sin(angle), std::cos(angle)});
}

PlacementPtr<GlassUDFGeometryFragmentProcessor> GlassUDFGeometryFragmentProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> mask,
    std::shared_ptr<TextureProxy> edgeMask, const GlassUDFGeometryParams& params,
    bool enableEdgeLighting) {
  if (allocator == nullptr || mask == nullptr) {
    return nullptr;
  }
  if (enableEdgeLighting && edgeMask == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLGlassUDFGeometryFragmentProcessor>(
      std::move(mask), std::move(edgeMask), params, enableEdgeLighting);
}

GLSLGlassUDFGeometryFragmentProcessor::GLSLGlassUDFGeometryFragmentProcessor(
    std::shared_ptr<TextureProxy> mask, std::shared_ptr<TextureProxy> edgeMask,
    const GlassUDFGeometryParams& params, bool enableEdgeLighting)
    : GlassUDFGeometryFragmentProcessor(std::move(mask), std::move(edgeMask), params,
                                        enableEdgeLighting) {
}

void GLSLGlassUDFGeometryFragmentProcessor::emitCode(EmitArgs& args) const {
  if (args.outputValue == INVALID_VALUE_ID || args.inputValue == INVALID_VALUE_ID ||
      args.textureSamplers == nullptr) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  auto ir = args.irBuilder;
  const auto maskSampler = args.samplerValue((*args.textureSamplers)[0]);
  if (maskSampler == INVALID_VALUE_ID) {
    ir->MarkFailed("the UDF geometry mask sampler has no IR value");
    return;
  }
  // The edge sampler rides the second slot when edge lighting is enabled; otherwise the mask
  // sampler fills the parameter and the folded branch never reads it.
  const auto edgeSampler =
      enableEdgeLighting ? args.samplerValue((*args.textureSamplers)[1]) : maskSampler;
  if (edgeSampler == INVALID_VALUE_ID) {
    ir->MarkFailed("the UDF geometry edge sampler has no IR value");
    return;
  }
  const auto shapeP0 = FragmentUniform<Float4>(ir, GlassUDFGeometryOp::GlassShapeP0);
  const auto shapeP1 = FragmentUniform<Float4>(ir, GlassUDFGeometryOp::GlassShapeP1);
  const auto fineMaskUV = FragmentUniform<Float4>(ir, GlassUDFGeometryOp::GlassFineMaskUV);
  const auto edgeSpan = FragmentUniform<Float2>(ir, GlassUDFGeometryOp::GlassEdgeSpan);
  const auto edgeMaskUV = FragmentUniform<Float4>(ir, GlassUDFGeometryOp::GlassEdgeMaskUV);
  const auto gradientRadius = FragmentUniform<Float1>(ir, GlassUDFGeometryOp::GlassGradientRadius);
  const auto lightDir = FragmentUniform<Float2>(ir, GlassUDFGeometryOp::GlassLightDir);
  ir->StoreOutput(args.outputValue,
                  GlassUDFGeometryOp::Emit(ir, Value<Texture2D>::Make(ir, maskSampler),
                                           Value<Texture2D>::Make(ir, edgeSampler),
                                           Value<Float4>::Make(ir, args.inputValue), shapeP0,
                                           shapeP1, fineMaskUV, edgeSpan, edgeMaskUV,
                                           gradientRadius, lightDir, enableEdgeLighting ? 1 : 0)
                      .id());
}

void GLSLGlassUDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                      UniformData* fragmentUniformData) const {
  // Without the mask the UDF sizes below cannot be derived; leaving the uniforms unwritten makes
  // the uniform upload check drop this draw instead of dereferencing a missing proxy.
  if (maskProxy == nullptr) {
    return;
  }
  fragmentUniformData->setData(
      GlassUDFGeometryOp::GlassShapeP0,
      std::array<float, 4>{params.halfW, params.halfH, params.udfPixelToLayerPixelX,
                           params.udfPixelToLayerPixelY});
  fragmentUniformData->setData(
      GlassUDFGeometryOp::GlassShapeP1,
      std::array<float, 4>{params.refractionFactor, params.splay, params.glassThickness,
                           params.edgeBandLayerPixels});
  fragmentUniformData->setData(GlassUDFGeometryOp::GlassGradientRadius,
                               params.gradientSampleRadiusLayerPixels);
  fragmentUniformData->setData(GlassUDFGeometryOp::GlassEdgeSpan,
                               std::array<float, 2>{params.edgeSpanX, params.edgeSpanY});
  float lightAngle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  fragmentUniformData->setData(GlassSDFRoundedOp::GlassLightDir,
                               std::array<float, 2>{std::sin(lightAngle), std::cos(lightAngle)});
  float textureWidth = static_cast<float>(maskProxy->width());
  float textureHeight = static_cast<float>(maskProxy->height());
  float coreWidth = std::round(params.halfW * 2.0f / params.udfPixelToLayerPixelX);
  float coreHeight = std::round(params.halfH * 2.0f / params.udfPixelToLayerPixelY);
  float scaleX = coreWidth / textureWidth;
  float scaleY = coreHeight / textureHeight;
  fragmentUniformData->setData(
      GlassUDFGeometryOp::GlassFineMaskUV,
      std::array<float, 4>{scaleX, scaleY, -params.textureOriginX / textureWidth,
                           -params.textureOriginY / textureHeight});
  float edgeScaleX = 1.0f;
  float edgeScaleY = 1.0f;
  float edgeOriginX = params.edgeTextureOriginX;
  float edgeOriginY = params.edgeTextureOriginY;
  if (enableEdgeLighting && edgeMaskProxy != nullptr) {
    float edgeTextureWidth = static_cast<float>(edgeMaskProxy->width());
    float edgeTextureHeight = static_cast<float>(edgeMaskProxy->height());
    float edgeCoreWidth = std::round(params.halfW * 2.0f / params.edgePixelToLayerPixelX);
    float edgeCoreHeight = std::round(params.halfH * 2.0f / params.edgePixelToLayerPixelY);
    edgeScaleX = edgeCoreWidth / edgeTextureWidth;
    edgeScaleY = edgeCoreHeight / edgeTextureHeight;
    edgeOriginX = -params.edgeTextureOriginX / edgeTextureWidth;
    edgeOriginY = -params.edgeTextureOriginY / edgeTextureHeight;
  }
  fragmentUniformData->setData(
      GlassUDFGeometryOp::GlassEdgeMaskUV,
      std::array<float, 4>{edgeScaleX, edgeScaleY, edgeOriginX, edgeOriginY});
}

}  // namespace tgfx
