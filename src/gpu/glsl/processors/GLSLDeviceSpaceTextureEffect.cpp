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
#include "GeneratedOps.gen.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/printers/ExprPrinter.h"

namespace tgfx {
namespace {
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
  auto& e = args.emit;
  auto* ir = e.ir;
  const auto deviceCoordMatrix = FragmentUniform<Float3x3>(ir, DEVICE_COORD_MATRIX);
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
