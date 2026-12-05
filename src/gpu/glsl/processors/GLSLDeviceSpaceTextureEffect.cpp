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
#include "gpu/ProgramBuilder.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/printers/ExprPrinter.h"
#include "gpu/ops/AlphaModulateOp.h"
#include "gpu/ops/MulAlphaOp.h"
#include "gpu/ops/tiled/DeviceCoordOp.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char DEVICE_COORD_MATRIX[] = "DeviceCoordMatrix";
}  // namespace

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
  auto programBuilder = args.programBuilder;
  ValueID deviceCoordMatrixValue = INVALID_VALUE_ID;
  {

    deviceCoordMatrixValue = FragmentUniform(args.irBuilder, DEVICE_COORD_MATRIX, SLType::Float3x3);
  }
  const auto& sampler = (*args.textureSamplers)[0];
  const int swizzleCode = ShaderBuilder::ReadSwizzleCode(programBuilder->samplerSwizzle(sampler));
  if (swizzleCode < 0) {
    args.irBuilder->MarkFailed("the device-space sampler swizzle has no read code");
    return;
  }
  if (!RequireInputOutput(InputsOf(args))) {
    return;
  }
  {
    const auto samplerValue = args.samplerValue(sampler);
    if (samplerValue == INVALID_VALUE_ID) {
      args.irBuilder->MarkFailed("the device-space sampler has no IR value");
      return;
    }
    const auto deviceCoordValue =
        DeviceCoordOp::Emit(args.irBuilder,
                            Value<Float3x3>::Make(args.irBuilder, deviceCoordMatrixValue),
                            FragCoord2D(args.irBuilder))
            .id();
    const auto deviceReadValue = args.irBuilder->CreateTextureSample(samplerValue, deviceCoordValue,
                                                                     "deviceRead", swizzleCode);
    const auto read = Value<Float4>::Make(args.irBuilder, deviceReadValue);
    const auto input = Value<Float4>::Make(args.irBuilder, args.inputValue);
    const auto result = textureProxy->isAlphaOnly()
                            ? AlphaModulateOp::Emit(args.irBuilder, read, input).id()
                            : MulAlphaOp::Emit(args.irBuilder, read, input).id();
    args.irBuilder->StoreOutput(args.outputValue, result);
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
  fragmentUniformData->setData(DEVICE_COORD_MATRIX, deviceCoordMatrix);
}
}  // namespace tgfx
