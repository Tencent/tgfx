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
#include "gpu/ProgramBuilder.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/emit/UniformStruct.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float3x3, DeviceCoordMatrix))

}  // namespace

DeviceSpaceTextureEffect::DeviceSpaceTextureEffect(std::shared_ptr<TextureProxy> textureProxy,
                                                   const Matrix& uvMatrix)
    : FragmentProcessor(ClassID()), textureProxy(std::move(textureProxy)), uvMatrix(uvMatrix) {
}

bool DeviceSpaceTextureEffect::isAlphaOnly() const {
  return textureProxy->isAlphaOnly();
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

void DeviceSpaceTextureEffect::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  auto p = FParameters::declare(ir);
  const auto deviceCoordMatrix = p.DeviceCoordMatrix;
  const auto& sampler = (*args.textureSamplers)[0];
  const auto deviceCoord = DeviceCoordOp::Emit(ir, deviceCoordMatrix, FragCoord2D(ir)).id();
  const auto read = Value<Float4>::Make(
      ir,
      ApplyReadSwizzle(ir, ir->CreateTextureSample(e.sampler(0).id(), deviceCoord, "deviceRead"),
                       args.programBuilder->samplerSwizzle(sampler)));
  const auto input = e.input();
  e.out(textureProxy->isAlphaOnly() ? AlphaModulateOp::Emit(ir, read, input)
                                    : MulAlphaOp::Emit(ir, read, input));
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

}  // namespace tgfx
