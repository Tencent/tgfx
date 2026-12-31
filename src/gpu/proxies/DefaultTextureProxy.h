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

#include "gpu/proxies/TextureProxy.h"

namespace tgfx {
class DefaultTextureProxy : public TextureProxy {
 public:
  std::shared_ptr<TextureView> getTextureView() const override;

 protected:
  DefaultTextureProxy(int width, int height, PixelFormat pixelFormat, bool mipmapped = false,
                      ImageOrigin origin = ImageOrigin::TopLeft);

  ScratchKey onGetScratchKey() const override;

  std::optional<uint32_t> onGetBatchViewKey() const override {
    return static_cast<uint32_t>(origin());
  }

 private:
  std::shared_ptr<Resource> instantiate() const final {
    return onMakeTexture(context);
  }

  virtual std::shared_ptr<TextureView> onMakeTexture(Context* context) const;

  friend class ProxyProvider;
};
}  // namespace tgfx
