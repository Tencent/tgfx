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
#include "gpu/resources/TextureView.h"

namespace tgfx {

GlassSDFGeometryFragmentProcessor::GlassSDFGeometryFragmentProcessor(
    GlassShapeType shapeType, const GlassSDFGeometryParams& params)
    : GlassShapeGeometryFragmentProcessor(ClassID()), shapeType(shapeType), params(params) {
}

void GlassSDFGeometryFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(shapeType));
  bytesKey->write(static_cast<uint32_t>(params.enableEdgeLighting));
}

GlassHeightFieldGeometryFragmentProcessor::GlassHeightFieldGeometryFragmentProcessor(
    std::shared_ptr<TextureProxy> heightField, std::shared_ptr<TextureProxy> bevelField,
    const GlassHeightFieldGeometryParams& params)
    : GlassShapeGeometryFragmentProcessor(ClassID()), heightFieldProxy(std::move(heightField)),
      bevelFieldProxy(std::move(bevelField)), params(params) {
}

void GlassHeightFieldGeometryFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(params.enableEdgeLighting));
}

size_t GlassHeightFieldGeometryFragmentProcessor::onCountTextureSamplers() const {
  return 2;
}

std::shared_ptr<Texture> GlassHeightFieldGeometryFragmentProcessor::onTextureAt(
    size_t index) const {
  auto proxy = index == 0 ? heightFieldProxy : (index == 1 ? bevelFieldProxy : nullptr);
  if (proxy == nullptr) {
    return nullptr;
  }
  auto textureView = proxy->getTextureView();
  return textureView == nullptr ? nullptr : textureView->getTexture();
}

SamplerState GlassHeightFieldGeometryFragmentProcessor::onSamplerStateAt(size_t) const {
  return SamplerState(TileMode::Decal, TileMode::Decal);
}

}  // namespace tgfx
