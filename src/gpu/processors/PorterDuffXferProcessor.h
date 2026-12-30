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

#include "gpu/BlendFormula.h"
#include "gpu/processors/XferProcessor.h"
#include "tgfx/core/BlendMode.h"

namespace tgfx {
class PorterDuffXferProcessor : public XferProcessor {
 public:
  static PlacementPtr<PorterDuffXferProcessor> Make(BlockAllocator* allocator, BlendMode blend,
                                                    DstTextureInfo dstTextureInfo);

  std::string name() const override {
    return "PorterDuffXferProcessor";
  }

  const TextureView* dstTextureView() const override;

  void computeProcessorKey(Context* context, BytesKey* bytesKey) const override;

  void prepare(ResourceAllocator* resources) override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  friend class BlockAllocator;

  PorterDuffXferProcessor(BlendMode blend, DstTextureInfo dstTextureInfo)
      : XferProcessor(ClassID()), blendMode(blend), dstTextureInfo(std::move(dstTextureInfo)) {
  }

  BlendMode blendMode = BlendMode::SrcOver;
  DstTextureInfo dstTextureInfo = {};

 public:
  Value<Float4> emitCode(const ShaderCtx& ctx) const override;

  void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;
};
}  // namespace tgfx
