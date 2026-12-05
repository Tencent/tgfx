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
//  unless required by applicable law or agreed to in writing, software distributed under
//  the license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "GLSLGlassRefractionFragmentProcessor.h"
#include <cmath>
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/ops/GlassRefractionOp.h"

namespace tgfx {

PlacementPtr<GlassRefractionFragmentProcessor> GlassRefractionFragmentProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> source,
    PlacementPtr<GlassShapeGeometryFragmentProcessor> geometry, const GlassRefractionParams& params,
    const Matrix& coordMatrix) {
  if (allocator == nullptr || source == nullptr || geometry == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLGlassRefractionFragmentProcessor>(
      std::move(source), std::move(geometry), params, coordMatrix);
}

GLSLGlassRefractionFragmentProcessor::GLSLGlassRefractionFragmentProcessor(
    std::shared_ptr<TextureProxy> source,
    PlacementPtr<GlassShapeGeometryFragmentProcessor> geometry, const GlassRefractionParams& params,
    const Matrix& coordMatrix)
    : GlassRefractionFragmentProcessor(std::move(source), std::move(geometry), params,
                                       coordMatrix) {
}

void GLSLGlassRefractionFragmentProcessor::emitCode(EmitArgs& args) const {
  // The IR route is the only route: the displacement math, the source reads, the edge light and
  // the final assembly live in the shared function, and the compile-time shape/effect flags ride
  // the call as int constants.
  if (args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("output value");
    return;
  }
  auto ir = args.irBuilder;
  const auto sampler = args.samplerValue((*args.textureSamplers)[0]);
  const auto texCoordValue = EmitPerspCoordIR(args.irBuilder, (*args.transformedCoords)[0]);
  if (sampler == INVALID_VALUE_ID || texCoordValue == INVALID_VALUE_ID) {
    ir->MarkFailed("the glass refraction inputs have no IR values");
    return;
  }
  const auto opticsP0 = FragmentUniform<Float4>(ir, GlassRefractionOp::GlassOpticsP0);
  const auto opticsP1 = FragmentUniform<Float4>(ir, GlassRefractionOp::GlassOpticsP1);
  const auto offsets = FragmentUniform<Float4>(ir, GlassRefractionOp::GlassOpticsP2);
  const auto mapping = FragmentUniform<Float4>(ir, GlassRefractionOp::GlassOpticsP3);
  const auto scaled = Mul(ir, texCoordValue, ir->CreateSwizzle(offsets.id(), "xy"));
  const auto glassUV = Add(ir, scaled, ir->CreateSwizzle(mapping.id(), "xy"));
  const auto zero = ir->CreateConstant(0.0f);
  const auto geometryInput = ir->CreateConstruct(SLType::Float4, {glassUV, zero, zero});
  const auto geometry = emitChildIR(geometryIndex, "glassGeometry", args, geometryInput);
  if (geometry == INVALID_VALUE_ID) {
    ir->MarkFailed("the glass geometry child has no IR output");
    return;
  }
  ir->StoreOutput(
      args.outputValue,
      GlassRefractionOp::Emit(
          ir, Value<Texture2D>::Make(ir, sampler), Value<Float2>::Make(ir, texCoordValue),
          Value<Float4>::Make(ir, geometry), opticsP0, opticsP1, offsets, mapping,
          params.shapeType == GlassShapeType::AlphaMask ? 1 : 0, params.dispersion >= 0.01f ? 1 : 0,
          params.lightIntensity > 0.0f ? 1 : 0)
          .id());
}

void GLSLGlassRefractionFragmentProcessor::onSetData(UniformData*,
                                                     UniformData* fragmentUniformData) const {
  float sourceWidth = static_cast<float>(sourceProxy->width());
  float sourceHeight = static_cast<float>(sourceProxy->height());
  fragmentUniformData->setData(GlassRefractionOp::GlassOpticsP0,
                               std::array<float, 4>{1.0f / sourceWidth, 1.0f / sourceHeight,
                                                    params.dispersion, params.maxDisplacement});

  // The precompiled refraction kernel dropped the directional-light angle term, so the runtime
  // emission matches it with a fixed head-on light instead of reviving the old field.
  float angle = params.lightAngle * static_cast<float>(M_PI) / 180.0f;
  float layerToSourceX = params.layerPixelToSourcePixelX;
  float layerToSourceY = params.layerPixelToSourcePixelY;
  if (layerToSourceX <= 0.0f) {
    layerToSourceX = params.origWidth > 0.0f ? sourceWidth / params.origWidth : 1.0f;
  }
  if (layerToSourceY <= 0.0f) {
    layerToSourceY = params.origHeight > 0.0f ? sourceHeight / params.origHeight : 1.0f;
  }
  fragmentUniformData->setData(
      GlassRefractionOp::GlassOpticsP1,
      std::array<float, 4>{layerToSourceX / sourceWidth, layerToSourceY / sourceHeight,
                           std::sin(angle), std::cos(angle)});

  float glassUVScaleX = params.glassUVScaleX > 0.0f ? params.glassUVScaleX : 1.0f / sourceWidth;
  float glassUVScaleY = params.glassUVScaleY > 0.0f ? params.glassUVScaleY : 1.0f / sourceHeight;
  fragmentUniformData->setData(GlassRefractionOp::GlassOpticsP2,
                               std::array<float, 4>{glassUVScaleX, glassUVScaleY,
                                                    params.lightIntensity, params.frost / 100.0f});
  fragmentUniformData->setData(
      GlassRefractionOp::GlassOpticsP3,
      std::array<float, 4>{params.glassUVOffsetX, params.glassUVOffsetY, 0.0f, 0.0f});
}

}  // namespace tgfx
