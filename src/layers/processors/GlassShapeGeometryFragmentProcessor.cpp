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
#include "gpu/resources/TextureView.h"

namespace tgfx {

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
  // A slot counts only when its proxy carries an instantiated view: a missing view keeps the
  // count down and the emission's sampler lookup fails the draw instead of binding a null.
  size_t count = maskProxy != nullptr && maskProxy->getTextureView() != nullptr ? 1 : 0;
  if (enableEdgeLighting && edgeMaskProxy != nullptr &&
      edgeMaskProxy->getTextureView() != nullptr) {
    count += 1;
  }
  return count;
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

Value<Float4> GlassSDFGeometryFragmentProcessor::emitCode(ShaderCtx& ctx) const {
  // The IR route is the only route: the whole shape computation (SDF, edge band, offset
  // distance, corner compensation, direction blend) lives in the shared functions, and the
  // compile-time shape and light choices pick the one this draw uses.
  auto p = FParameters::declare(ctx);
  const auto& shapeP0 = p.GlassShapeP0;
  const auto& shapeP1 = p.GlassShapeP1;
  const auto input = ctx.input();
  // The text route emits the light block only when the light is enabled, so each shape carries a
  // variant with and without it.
  if (shapeType == GlassShapeType::RoundedRect) {
    if (params.enableEdgeLighting) {
      return ops::GlassSDFRounded(ctx, input, shapeP0, shapeP1, p.GlassLightDir);
    }
    return ops::GlassSDFRoundedNoEdgeLight(ctx, input, shapeP0, shapeP1);
  }
  if (params.enableEdgeLighting) {
    return ops::GlassSFDEllipse(ctx, input, shapeP0, shapeP1, p.GlassLightDir);
  }
  return ops::GlassSFDEllipseNoEdgeLight(ctx, input, shapeP0, shapeP1);
}

void GlassSDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                  UniformData* fragmentUniformData) const {
  FParameters p = {};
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

Value<Float4> GlassUDFGeometryFragmentProcessor::emitCode(ShaderCtx& ctx) const {
  const auto maskHandle = ctx.samplerHandle(0);
  const auto maskSampler = ctx.samplerOf(maskHandle);
  const auto maskReadSwizzle = ctx.samplerReadSwizzleMode(maskHandle);
  auto p = FParameters::declare(ctx);
  const auto& shapeP0 = p.GlassShapeP0;
  const auto& shapeP1 = p.GlassShapeP1;
  const auto& fineMaskUV = p.GlassFineMaskUV;
  const auto& gradientRadius = p.GlassGradientRadius;
  const auto& lightDir = p.GlassLightDir;
  // The text route emits the edge block only when the light is enabled, so the variant without it
  // never reads the edge sampler or the edge uniforms.
  if (!enableEdgeLighting) {
    return ops::GlassUDFGeometryNoEdgeLight(ctx, maskSampler, ctx.input(), shapeP0, shapeP1,
                                            fineMaskUV, gradientRadius, lightDir,
                                            ctx.constant(maskReadSwizzle));
  }
  const auto edgeHandle = ctx.samplerHandle(1);
  return ops::GlassUDFGeometry(ctx, maskSampler, ctx.samplerOf(edgeHandle), ctx.input(), shapeP0,
                               shapeP1, fineMaskUV, p.GlassEdgeSpan, p.GlassEdgeMaskUV,
                               gradientRadius, lightDir, ctx.constant(maskReadSwizzle),
                               ctx.constant(ctx.samplerReadSwizzleMode(edgeHandle)));
}

void GlassUDFGeometryFragmentProcessor::onSetData(UniformData*,
                                                  UniformData* fragmentUniformData) const {
  // Without the mask the UDF sizes below cannot be derived; leaving the uniforms unwritten makes
  // the uniform upload check drop this draw instead of dereferencing a missing proxy.
  if (maskProxy == nullptr) {
    return;
  }
  FParameters p = {};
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
