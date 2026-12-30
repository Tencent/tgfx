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

#include "layers/processors/GlassRefractionFragmentProcessor.h"
#include <cmath>
#include "GeneratedOps.gen.h"
#include "gpu/ResourceAllocator.h"
#include "gpu/resources/TextureView.h"
#include "layers/processors/GlassShapeGeometryFragmentProcessor.h"

namespace tgfx {

GlassRefractionFragmentProcessor::GlassRefractionFragmentProcessor(
    std::shared_ptr<TextureProxy> source,
    PlacementPtr<GlassShapeGeometryFragmentProcessor> geometry, const GlassRefractionParams& params,
    const Matrix& coordMatrix)
    : FragmentProcessor(ClassID()), sourceProxy(std::move(source)), params(params),
      coordTransform(coordMatrix) {
  addCoordTransform(&coordTransform);
  geometryIndex = registerChildProcessor(std::move(geometry));
}

void GlassRefractionFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = 0;
  if (hasDispersion()) {
    flags |= 1;
  }
  if (params.lightIntensity > 0.0f) {
    flags |= 2;
  }
  bytesKey->write(flags);
  bytesKey->write(static_cast<uint32_t>(params.shapeType));
}

size_t GlassRefractionFragmentProcessor::onCountTextureSamplers() const {
  return sourceProxy->getTextureView() != nullptr ? 1 : 0;
}

std::shared_ptr<Texture> GlassRefractionFragmentProcessor::onTextureAt(size_t) const {
  auto textureView = sourceProxy->getTextureView();
  return textureView == nullptr ? nullptr : textureView->getTexture();
}

SamplerState GlassRefractionFragmentProcessor::onSamplerStateAt(size_t) const {
  return SamplerState(TileMode::Clamp, TileMode::Clamp);
}

PlacementPtr<GlassRefractionFragmentProcessor> GlassRefractionFragmentProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> source,
    PlacementPtr<GlassShapeGeometryFragmentProcessor> geometry, const GlassRefractionParams& params,
    const Matrix& coordMatrix) {
  if (allocator == nullptr || source == nullptr || geometry == nullptr) {
    return nullptr;
  }
  return allocator->make<GlassRefractionFragmentProcessor>(std::move(source), std::move(geometry),
                                                           params, coordMatrix);
}

Value<Float4> GlassRefractionFragmentProcessor::emitCode(ShaderCtx& ctx) const {
  // The IR route is the only route: the displacement math, the source reads, the edge light and
  // the final assembly live in the shared function, and the compile-time shape/effect flags ride
  // the call as int constants.
  const auto samplerHandle = ctx.samplerHandle(0);
  const auto sampler = ctx.samplerOf(samplerHandle);
  const auto texCoord = ctx.perspCoord(0);
  auto p = FParameters::declare(ctx);
  const auto& opticsP0 = p.GlassOpticsP0;
  const auto& opticsP1 = p.GlassOpticsP1;
  const auto& offsets = p.GlassOpticsP2;
  const auto& mapping = p.GlassOpticsP3;
  const auto glassUV = texCoord * offsets.xy() + mapping.xy();
  const auto zero = ctx.constant(0.0f);
  const auto geometryInput = ctx.construct<Float4>(glassUV, zero, zero);
  const auto geometry = emitChild(geometryIndex, ctx, geometryInput);
  // The text route decides the shape clamp, the chromatic split and the edge light with three
  // independent C++ ifs, so each combination is its own operator and no flag reaches the shader.
  const bool udfShape = params.shapeType == GlassShapeType::AlphaMask;
  const bool dispersion = hasDispersion();
  const bool lighting = params.lightIntensity > 0.0f;
  const auto readSwizzle = ctx.constant(ctx.samplerReadSwizzleMode(samplerHandle));
  if (udfShape) {
    if (dispersion) {
      return lighting
                 ? ops::GlassRefractionUDFDispersionLight(ctx, sampler, texCoord, geometry,
                                                          opticsP0, opticsP1, offsets, readSwizzle)
                 : ops::GlassRefractionUDFDispersionNoLight(ctx, sampler, texCoord, geometry,
                                                            opticsP0, opticsP1, readSwizzle);
    }
    return lighting ? ops::GlassRefractionUDFPlainLight(ctx, sampler, texCoord, geometry, opticsP0,
                                                        opticsP1, offsets, readSwizzle)
                    : ops::GlassRefractionUDFPlainNoLight(ctx, sampler, texCoord, geometry,
                                                          opticsP0, opticsP1, readSwizzle);
  }
  if (dispersion) {
    return lighting
               ? ops::GlassRefractionSDFDispersionLight(ctx, sampler, texCoord, geometry, opticsP0,
                                                        opticsP1, offsets, readSwizzle)
               : ops::GlassRefractionSDFDispersionNoLight(ctx, sampler, texCoord, geometry,
                                                          opticsP0, opticsP1, readSwizzle);
  }
  return lighting ? ops::GlassRefractionSDFPlainLight(ctx, sampler, texCoord, geometry, opticsP0,
                                                      opticsP1, offsets, readSwizzle)
                  : ops::GlassRefractionSDFPlainNoLight(ctx, sampler, texCoord, geometry, opticsP0,
                                                        opticsP1, readSwizzle);
}

void GlassRefractionFragmentProcessor::onSetData(UniformData*,
                                                 UniformData* fragmentUniformData) const {
  float sourceWidth = static_cast<float>(sourceProxy->width());
  float sourceHeight = static_cast<float>(sourceProxy->height());
  FParameters p = {};
  p.GlassOpticsP0 = {1.0f / sourceWidth, 1.0f / sourceHeight, params.dispersion,
                     params.maxDisplacement};

  // The directional light lives in the geometry processor (GlassLightDir), so the refraction
  // uniforms carry only the layer-pixel-to-source-pixel ratio.
  float layerToSourceX = params.layerPixelToSourcePixelX;
  float layerToSourceY = params.layerPixelToSourcePixelY;
  if (layerToSourceX <= 0.0f) {
    layerToSourceX = params.origWidth > 0.0f ? sourceWidth / params.origWidth : 1.0f;
  }
  if (layerToSourceY <= 0.0f) {
    layerToSourceY = params.origHeight > 0.0f ? sourceHeight / params.origHeight : 1.0f;
  }
  p.GlassOpticsP1 = {layerToSourceX / sourceWidth, layerToSourceY / sourceHeight};

  float glassUVScaleX = params.glassUVScaleX > 0.0f ? params.glassUVScaleX : 1.0f / sourceWidth;
  float glassUVScaleY = params.glassUVScaleY > 0.0f ? params.glassUVScaleY : 1.0f / sourceHeight;
  p.GlassOpticsP2 = {glassUVScaleX, glassUVScaleY, params.lightIntensity, params.frost / 100.0f};
  p.GlassOpticsP3 = {params.glassUVOffsetX, params.glassUVOffsetY, 0.0f, 0.0f};
  p.upload(fragmentUniformData);
}

void GlassRefractionFragmentProcessor::onPrepareResources(ResourceAllocator* resources) {
  resources->acquire(sourceProxy);
}

}  // namespace tgfx
