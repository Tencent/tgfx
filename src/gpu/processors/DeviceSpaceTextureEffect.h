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

#pragma once

#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {
class DeviceSpaceTextureEffect : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  static PlacementPtr<DeviceSpaceTextureEffect> Make(BlockAllocator* allocator,
                                                     std::shared_ptr<TextureProxy> textureProxy,
                                                     const Matrix& uvMatrix);

  std::string name() const override {
    return "DeviceSpaceTextureEffect";
  }

  bool isAlphaOnly() const;

  bool hasPerspective() const {
    return uvMatrix.hasPerspective();
  }

  /** The texture this effect samples. */
  const std::shared_ptr<TextureProxy>& getTextureProxy() const {
    return textureProxy;
  }

  /** The matrix mapping destination device coordinates to this effect's sampling space. */
  const Matrix& getUVMatrix() const {
    return uvMatrix;
  }

 protected:
  DeviceSpaceTextureEffect(std::shared_ptr<TextureProxy> textureProxy, const Matrix& uvMatrix);

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  size_t onCountTextureSamplers() const override;

  std::shared_ptr<Texture> onTextureAt(size_t) const override;

  std::shared_ptr<TextureProxy> textureProxy = nullptr;
  Matrix uvMatrix = {};

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float3x3, DeviceCoordMatrix))
  // clang-format on
};
}  // namespace tgfx
