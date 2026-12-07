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

#include "layers/processors/GlassShapeGeometryFragmentProcessor.h"
#include <cmath>
#include "GeneratedOps.gen.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/resources/TextureView.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParametersSDF, (Float4, GlassShapeP0), (Float4, GlassShapeP1),
                    (Float2, GlassLightDir))

TGFX_UNIFORM_STRUCT(FParametersUDF, (Float4, GlassShapeP0), (Float4, GlassShapeP1),
                    (Float4, GlassFineMaskUV), (Float2, GlassEdgeSpan), (Float4, GlassEdgeMaskUV),
                    (Float1, GlassGradientRadius), (Float2, GlassLightDir))

}  // namespace

GlassSDFGeometryFragmentProcessor::GlassSDFGeometryFragmentProcessor(
    GlassShapeType shapeType, const GlassSDFGeometryParams& params)
    : GlassShapeGeometryFragmentProcessor(ClassID()), shapeType(shapeType), params(params) {
}

GlassUDFGeometryFragmentProcessor::GlassUDFGeometryFragmentProcessor(
    std::shared_ptr<TextureProxy> mask, std::shared_ptr<TextureProxy> edgeMask,
    const GlassUDFGeometryParams& params, bool enableEdgeLighting)
    : GlassShapeGeometryFragmentProcessor(ClassID()), maskProxy(std::move(mask)),
      edgeMaskProxy(std::move(edgeMask)), params(params), enableEdgeLighting(enableEdgeLighting) {
}

size_t GlassUDFGeometryFragmentProcessor::onCountTextureSamplers() const {
  return enableEdgeLighting ? 2 : 1;
}

std::shared_ptr<Texture> GlassUDFGeometryFragmentProcessor::onTextureAt(size_t index) const {
  auto proxy = index == 0 ? maskProxy : edgeMaskProxy;
  if (proxy == nullptr) {
    return nullptr;
  }
  auto textureView = proxy->getTextureView();
  return textureView == nullptr ? nullptr : textureView->getTexture();
}

SamplerState GlassUDFGeometryFragmentProcessor::onSamplerStateAt(size_t) const {
  return SamplerState(TileMode::Decal, TileMode::Decal);
}

void GlassSDFGeometryFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(shapeType));
  bytesKey->write(static_cast<uint32_t>(params.enableEdgeLighting));
}

void GlassUDFGeometryFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(enableEdgeLighting));
}

PlacementPtr<GlassSDFGeometryFragmentProcessor> GlassSDFGeometryFragmentProcessor::Make(
    BlockAllocator* allocator, GlassShapeType shapeType, const GlassSDFGeometryParams& params) {
  if (allocator == nullptr || shapeType == GlassShapeType::AlphaMask) {
    return nullptr;
  }
  return allocator->make<GlassSDFGeometryFragmentProcessor>(shapeType, params);
}

void GlassSDFGeometryFragmentProcessor::emitCode(EmitArgs& args) const {
  // The IR route is the only route: the whole shape computation (SDF, edge band, offset
  // distance, corner compensation, direction blend) lives in the two shared functions, and the
  // compile-time shape choice picks the one this draw uses.
  auto& e = args.emit;
  auto* ir = e.ir;
  auto p = FParametersSDF::declare(ir);
  const auto& shapeP0 = p.GlassShapeP0;
  const auto& shapeP1 = p.GlassShapeP1;
  const auto& lightDir = p.GlassLightDir;
  const auto input = e.input();
  const auto edgeOn = params.enableEdgeLighting ? 1 : 0;
  if (shapeType == GlassShapeType::RoundedRect) {
    e.out(GlassSDFRoundedOp::Emit(ir, input, shapeP0, shapeP1, lightDir, edgeOn));
  } else {
    e.out(GlassSFDEllipseOp::Emit(ir, input, shapeP0, shapeP1, lightDir, edgeOn));
  }
}

void GlassSDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                  UniformData* fragmentUniformData) const {
  FParametersSDF p = {};
  p.GlassShapeP0 = {params.halfW, params.halfH, params.cornerRadius, params.glassThickness};
  p.GlassShapeP1 = {params.refractionFactor, params.splay, params.glassThickness,
                    params.edgeBandLayerPixels};
  float angle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  p.GlassLightDir = {std::sin(angle), std::cos(angle)};
  p.upload(fragmentUniformData);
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
  return allocator->make<GlassUDFGeometryFragmentProcessor>(std::move(mask), std::move(edgeMask),
                                                            params, enableEdgeLighting);
}

void GlassUDFGeometryFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  const auto maskSampler = e.sampler(0);
  // The edge sampler rides the second slot when edge lighting is enabled; otherwise the mask
  // sampler fills the parameter and the folded branch never reads it.
  const auto edgeSampler = enableEdgeLighting ? e.sampler(1) : maskSampler;
  auto p = FParametersUDF::declare(ir);
  const auto& shapeP0 = p.GlassShapeP0;
  const auto& shapeP1 = p.GlassShapeP1;
  const auto& fineMaskUV = p.GlassFineMaskUV;
  const auto& edgeSpan = p.GlassEdgeSpan;
  const auto& edgeMaskUV = p.GlassEdgeMaskUV;
  const auto& gradientRadius = p.GlassGradientRadius;
  const auto& lightDir = p.GlassLightDir;
  e.out(GlassUDFGeometryOp::Emit(ir, maskSampler, edgeSampler, e.input(), shapeP0, shapeP1,
                                 fineMaskUV, edgeSpan, edgeMaskUV, gradientRadius, lightDir,
                                 enableEdgeLighting ? 1 : 0));
}

void GlassUDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                  UniformData* fragmentUniformData) const {
  // Without the mask the UDF sizes below cannot be derived; leaving the uniforms unwritten makes
  // the uniform upload check drop this draw instead of dereferencing a missing proxy.
  if (maskProxy == nullptr) {
    return;
  }
  FParametersUDF p = {};
  p.GlassShapeP0 = {params.halfW, params.halfH, params.udfPixelToLayerPixelX,
                    params.udfPixelToLayerPixelY};
  p.GlassShapeP1 = {params.refractionFactor, params.splay, params.glassThickness,
                    params.edgeBandLayerPixels};
  p.GlassGradientRadius = params.gradientSampleRadiusLayerPixels;
  p.GlassEdgeSpan = {params.edgeSpanX, params.edgeSpanY};
  float lightAngle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  p.GlassLightDir = {std::sin(lightAngle), std::cos(lightAngle)};
  float textureWidth = static_cast<float>(maskProxy->width());
  float textureHeight = static_cast<float>(maskProxy->height());
  float coreWidth = std::round(params.halfW * 2.0f / params.udfPixelToLayerPixelX);
  float coreHeight = std::round(params.halfH * 2.0f / params.udfPixelToLayerPixelY);
  float scaleX = coreWidth / textureWidth;
  float scaleY = coreHeight / textureHeight;
  p.GlassFineMaskUV = {scaleX, scaleY, -params.textureOriginX / textureWidth,
                       -params.textureOriginY / textureHeight};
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
  p.GlassEdgeMaskUV = {edgeScaleX, edgeScaleY, edgeOriginX, edgeOriginY};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
