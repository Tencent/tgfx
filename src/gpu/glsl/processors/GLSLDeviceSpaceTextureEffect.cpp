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

#include "GLSLDeviceSpaceTextureEffect.h"
#include "GeneratedProcessorUniforms.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"

namespace tgfx {
PlacementPtr<DeviceSpaceTextureEffect> DeviceSpaceTextureEffect::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> textureProxy, const Matrix& uvMatrix) {
  if (textureProxy == nullptr) {
    return nullptr;
  }
  return allocator->make<GLSLDeviceSpaceTextureEffect>(std::move(textureProxy), uvMatrix);
}

GLSLDeviceSpaceTextureEffect::GLSLDeviceSpaceTextureEffect(
    std::shared_ptr<TextureProxy> textureProxy, const Matrix& uvMatrix)
    : DeviceSpaceTextureEffect(std::move(textureProxy), uvMatrix) {
}

void GLSLDeviceSpaceTextureEffect::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto uniformHandler = args.uniformHandler;
  ValueID deviceCoordMatrixValue = INVALID_VALUE_ID;
  if (args.irBuilder != nullptr) {
    deviceCoordMatrixValue = DeviceSpaceDeclare::DeviceCoordMatrix(args.irBuilder);
  }
  const auto& sampler = (*args.textureSamplers)[0];
  const int swizzleCode =
      ShaderBuilder::ReadSwizzleCode(uniformHandler->getSamplerSwizzle(sampler));
  auto coordEntry = fragBuilder->appendFunction("tgfxDeviceCoord");
  auto readEntry = fragBuilder->appendFunction("tgfxTextureSample");
  auto mulEntry = fragBuilder->appendFunction(textureProxy->isAlphaOnly() ? "tgfxAlphaModulate"
                                                                          : "tgfxMulAlpha");
  if (args.irBuilder == nullptr) {
    return;
  }
  if (coordEntry.empty() || readEntry.empty() || mulEntry.empty() || swizzleCode < 0) {
    args.irBuilder->MarkFailed("the device-space functions are missing from the bundle");
    return;
  }
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    return;
  }
  {
    const auto samplerValue = args.samplerValue(sampler);
    if (samplerValue == INVALID_VALUE_ID) {
      args.irBuilder->MarkFailed("the device-space sampler has no IR value");
      return;
    }
    const auto matrixValue = deviceCoordMatrixValue;
    const auto fragCoordValue = args.irBuilder->CreateBuiltin(IRBuiltin::FragCoord, SLType::Float4);
    const auto xyValue = args.irBuilder->CreateSwizzle(fragCoordValue, SLType::Float2, "xy");
    const auto deviceCoordValue = args.irBuilder->CreateCall(
        OperatorID::DeviceCoord, SLType::Float2, {matrixValue, xyValue}, "deviceCoord");
    const auto deviceReadValue = args.irBuilder->CreateTextureSample(
        samplerValue, deviceCoordValue, SLType::Float4, "deviceRead",
        uniformHandler->getSamplerVariable(sampler).type(), swizzleCode);
    const auto op = textureProxy->isAlphaOnly() ? OperatorID::AlphaModulate : OperatorID::MulAlpha;
    const auto result =
        args.irBuilder->CreateCall(static_cast<OperatorID>(op), SLType::Float4,
                                   {deviceReadValue, args.inputValue}, args.outputColor);
    args.irBuilder->StoreOutput(args.outputValue, result);

    std::string coordExpression = {};
    std::string readExpression = {};
    std::string mulExpression = {};
    std::string error = {};
    if (!GLSLOperatorEmitter::EmitValue(args.irBuilder->IR(), deviceCoordValue, &coordExpression,
                                        &error) ||
        !GLSLOperatorEmitter::EmitValue(args.irBuilder->IR(), deviceReadValue, &readExpression,
                                        &error) ||
        !GLSLOperatorEmitter::EmitValue(args.irBuilder->IR(), result, &mulExpression, &error)) {
      args.irBuilder->MarkFailed(error);
      return;
    }
    const auto samplerName = uniformHandler->getSamplerVariable(sampler).name();
  }
}

void GLSLDeviceSpaceTextureEffect::onSetData(UniformData* /*vertexUniformData*/,
                                             UniformData* fragmentUniformData) const {
  auto textureView = textureProxy->getTextureView();
  if (textureView == nullptr) {
    return;
  }
  auto deviceCoordMatrix = uvMatrix;
  auto scale = textureView->getTextureCoord(1, 1);
  deviceCoordMatrix.postScale(scale.x, scale.y);
  DeviceSpaceFragmentUniforms uniforms = {};
  uniforms.DeviceCoordMatrix = deviceCoordMatrix;
  uniforms.upload(fragmentUniformData);
}
}  // namespace tgfx
