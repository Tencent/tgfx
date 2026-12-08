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

#pragma once

#include <webgpu/webgpu.h>
#include "gpu/proxies/RenderTargetProxy.h"

namespace tgfx {

class WebGPUDrawableProxy : public RenderTargetProxy {
 public:
  WebGPUDrawableProxy(Context* context, int width, int height, WGPUSurface surface,
                      WGPUTextureFormat format, PixelFormat pixelFormat, bool presentSupported);

  ~WebGPUDrawableProxy() override;

  Context* getContext() const override;
  int width() const override;
  int height() const override;
  PixelFormat format() const override;
  int sampleCount() const override;
  ImageOrigin origin() const override;
  bool externallyOwned() const override;
  std::shared_ptr<TextureView> getTextureView() const override;
  std::shared_ptr<RenderTarget> getRenderTarget() const override;

  void present();
  void releaseDrawable();

  void onPresentFrame(Context* context) override;

  void onDiscardFrame(Context* context) override;

 private:
  Context* _context = nullptr;
  int _width = 0;
  int _height = 0;
  WGPUSurface _surface = nullptr;
  WGPUTextureFormat _wgpuFormat = WGPUTextureFormat_BGRA8Unorm;
  PixelFormat _pixelFormat = PixelFormat::BGRA_8888;
  mutable WGPUTexture _surfaceTexture = nullptr;
  mutable WGPUTextureView _surfaceTextureView = nullptr;
  mutable std::shared_ptr<RenderTarget> _renderTarget = nullptr;
  // Resolved at creation: whether the JS bundle can present a frame on this window's thread.
  bool _presentSupported = false;
};

}  // namespace tgfx
