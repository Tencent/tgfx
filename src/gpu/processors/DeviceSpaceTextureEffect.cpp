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

#include "DeviceSpaceTextureEffect.h"
#include "GeneratedOps.gen.h"
#include "gpu/ResourceAllocator.h"

namespace tgfx {

DeviceSpaceTextureEffect::DeviceSpaceTextureEffect(std::shared_ptr<TextureProxy> textureProxy,
                                                   const Matrix& uvMatrix)
    : FragmentProcessor(ClassID()), textureProxy(std::move(textureProxy)), uvMatrix(uvMatrix) {
  setEstimatedTextureSamplerCount(this->textureProxy != nullptr ? 1 : 0);
}

void DeviceSpaceTextureEffect::onComputeProcessorKey(BytesKey* bytesKey) const {
  // Sometimes textureProxy->isAlphaOnly() != texture->isAlphaOnly(); the emission branches on the
  // proxy's flag, so the key must carry the flag the shader builds on.
  bytesKey->write(textureProxy->isAlphaOnly() ? 1 : 0);
}

size_t DeviceSpaceTextureEffect::onCountTextureSamplers() const {
  return textureProxy->getTextureView() ? 1 : 0;
}

std::shared_ptr<Texture> DeviceSpaceTextureEffect::onTextureAt(size_t) const {
  auto textureView = textureProxy->getTextureView();
  return textureView == nullptr ? nullptr : textureView->getTexture();
}

PlacementPtr<DeviceSpaceTextureEffect> DeviceSpaceTextureEffect::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> textureProxy, const Matrix& uvMatrix) {
  if (textureProxy == nullptr) {
    return nullptr;
  }
  return allocator->make<DeviceSpaceTextureEffect>(std::move(textureProxy), uvMatrix);
}

Value<Float4> DeviceSpaceTextureEffect::emitCode(ShaderCtx& ctx) const {
  auto params = FParameters::declare(ctx);
  const auto sampler = ctx.samplerHandle(0);
  const auto deviceCoord = ops::DeviceCoord(ctx, params.DeviceCoordMatrix, ctx.fragCoord());
  const auto texel = ctx.sample(sampler, deviceCoord);
  const auto input = ctx.input();
  return textureProxy->isAlphaOnly() ? ops::AlphaModulate(ctx, texel, input)
                                     : ops::MulAlpha(ctx, texel, input);
}

void DeviceSpaceTextureEffect::onSetData(UniformData* /*vertexUniformData*/,
                                         UniformData* fragmentUniformData) const {
  auto textureView = textureProxy->getTextureView();
  if (textureView == nullptr) {
    return;
  }
  auto deviceCoordMatrix = uvMatrix;
  auto scale = textureView->getTextureCoord(1, 1);
  deviceCoordMatrix.postScale(scale.x, scale.y);
  FParameters p = {};
  p.DeviceCoordMatrix = deviceCoordMatrix;
  p.upload(fragmentUniformData);
}

void DeviceSpaceTextureEffect::onPrepareResources(ResourceAllocator* resources) {
  resources->acquire(textureProxy);
}
}  // namespace tgfx
