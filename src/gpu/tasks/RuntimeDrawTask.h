/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "RenderTask.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/proxies/VertexBufferView.h"
#include "tgfx/gpu/RuntimeEffect.h"

namespace tgfx {
struct RuntimeInputTexture {
  std::shared_ptr<TextureProxy> textureProxy = nullptr;
  std::shared_ptr<ColorSpace> colorSpace = nullptr;
};

struct RuntimeDrawTextures {
  template <typename Visitor>
  void gatherResources(Visitor visit) const {
    visit(target);
    for (const auto& input : inputs) {
      visit(input.textureProxy);
    }
  }

  std::shared_ptr<RenderTargetProxy> target;
  std::vector<RuntimeInputTexture> inputs;
};

class RuntimeDrawTask : public RenderTask {
 public:
  RuntimeDrawTask(BlockAllocator* allocator, std::shared_ptr<RenderTargetProxy> target,
                  std::vector<RuntimeInputTexture> inputs, std::shared_ptr<RuntimeEffect> effect,
                  const Point& offset);

  void execute(CommandEncoder* encoder) override;

 private:
  // RuntimeEffect::onDraw() may retain the underlying textures beyond this task.
  ResourceMember<RuntimeDrawTextures, ResourceUsage::MayEscape> textures;
  ResourceMember<std::vector<std::shared_ptr<VertexBufferView>>> inputVertexBuffers{this};
  std::shared_ptr<RuntimeEffect> effect = nullptr;
  Point offset = {};

  static std::shared_ptr<TextureView> GetFlatTextureView(
      BlockAllocator* allocator, CommandEncoder* encoder,
      const RuntimeInputTexture* textureProxyWithCS, VertexBufferView* vertexProxyView,
      std::shared_ptr<ColorSpace> dstColorSpace);
};
}  // namespace tgfx
