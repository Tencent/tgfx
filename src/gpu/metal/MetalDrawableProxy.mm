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

#include "MetalDrawableProxy.h"
#import <Metal/Metal.h>
#include "gpu/metal/MetalCommandQueue.h"
#include "gpu/resources/RenderTarget.h"
#include "platform/apple/ObjcWeakReference.h"
#include "tgfx/gpu/Backend.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/gpu/metal/MetalTypes.h"

namespace tgfx {
// Returns the layer's next drawable retained (+1), or nil if none is available.
static id<CAMetalDrawable> AcquireMetalDrawable(CAMetalLayer* metalLayer) {
  if (metalLayer == nil) {
    return nil;
  }
  id<CAMetalDrawable> metalDrawable = nil;
  @autoreleasepool {
    // Retain inside the pool so the drawable outlives it.
    metalDrawable = [[metalLayer nextDrawable] retain];
  }
  return metalDrawable;
}

static BackendRenderTarget MakeBackendRenderTarget(id<CAMetalDrawable> drawable) {
  MetalTextureInfo metalInfo = {};
  metalInfo.texture = (__bridge const void*)drawable.texture;
  metalInfo.format = static_cast<unsigned>(drawable.texture.pixelFormat);
  return BackendRenderTarget(metalInfo, static_cast<int>(drawable.texture.width),
                             static_cast<int>(drawable.texture.height));
}

MetalDrawableProxy::MetalDrawableProxy(Context* context, int width, int height,
                                       CAMetalLayer* metalLayer, PixelFormat format)
    : _context(context), _width(width), _height(height), _format(format) {
  ObjcInitWeak(&_metalLayer, metalLayer);
}

MetalDrawableProxy::~MetalDrawableProxy() {
  [_metalDrawable release];
  _metalDrawable = nil;
  ObjcDestroyWeak(&_metalLayer);
}

Context* MetalDrawableProxy::getContext() const {
  return _context;
}

int MetalDrawableProxy::width() const {
  return _width;
}

int MetalDrawableProxy::height() const {
  return _height;
}

PixelFormat MetalDrawableProxy::format() const {
  return _format;
}

int MetalDrawableProxy::sampleCount() const {
  return 1;
}

ImageOrigin MetalDrawableProxy::origin() const {
  return ImageOrigin::TopLeft;
}

bool MetalDrawableProxy::externallyOwned() const {
  return true;
}

std::shared_ptr<TextureView> MetalDrawableProxy::getTextureView() const {
  return nullptr;
}

std::shared_ptr<RenderTarget> MetalDrawableProxy::getRenderTarget() const {
  if (_renderTarget == nullptr) {
    // The drawable is acquired lazily when the batch is encoded.
    auto window = _presentingWindow.lock();
    if (!window) {
      return nullptr;
    }
    auto metalLayer = ObjcRetainWeak<CAMetalLayer>(&_metalLayer);
    if (metalLayer == nil) {
      return nullptr;
    }
    auto drawable = AcquireMetalDrawable(metalLayer);
    [metalLayer release];
    if (drawable == nil) {
      return nullptr;
    }
    [_metalDrawable release];
    _metalDrawable = drawable;
    _renderTarget = RenderTarget::MakeFrom(_context, MakeBackendRenderTarget(_metalDrawable),
                                           ImageOrigin::TopLeft);
    if (_renderTarget == nullptr) {
      // Do not present a frame without a render target; a later call retries.
      return nullptr;
    }
  }
  return _renderTarget;
}

id<CAMetalDrawable> MetalDrawableProxy::getMetalDrawable() const {
  return _metalDrawable;
}

void MetalDrawableProxy::onSchedulePresentation(Context* context) {
  if (!hasRenderTarget()) {
    return;
  }
  auto drawable = getMetalDrawable();
  if (drawable == nil) {
    return;
  }
  // Present after the command buffer completes; the command buffer retains the drawable.
  auto metalQueue = static_cast<MetalCommandQueue*>(context->gpu()->queue());
  metalQueue->schedulePresent(drawable);
}

void MetalDrawableProxy::onPresentFrame(Context*) {
  releaseDrawable();
}

void MetalDrawableProxy::onDiscardFrame(Context*) {
  releaseDrawable();
}

void MetalDrawableProxy::releaseDrawable() {
  [_metalDrawable release];
  _metalDrawable = nil;
  _renderTarget = nullptr;
}

}  // namespace tgfx
