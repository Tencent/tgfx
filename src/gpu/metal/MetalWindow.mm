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

#include "tgfx/gpu/metal/MetalWindow.h"
#import <Foundation/Foundation.h>
#import <MetalKit/MetalKit.h>
#include "core/utils/Log.h"
#include "gpu/metal/MetalDefines.h"
#include "gpu/metal/MetalDrawableProxy.h"
#include "platform/apple/CGColorSpaceUtil.h"
#include "platform/apple/ObjcWeakReference.h"

namespace tgfx {

static void ApplyColorSpace(CAMetalLayer* layer, const std::shared_ptr<ColorSpace>& colorSpace) {
  if (colorSpace != nullptr && !ColorSpace::Equals(colorSpace.get(), ColorSpace::SRGB().get())) {
    auto cgColorSpace = CreateCGColorSpace(colorSpace);
    layer.colorspace = cgColorSpace;
    CFRelease(cgColorSpace);
  }
}

std::shared_ptr<MetalWindow> MetalWindow::MakeFrom(CAMetalLayer* layer,
                                                   std::shared_ptr<MetalDevice> device,
                                                   std::shared_ptr<ColorSpace> colorSpace,
                                                   bool vsyncEnabled) {
  if (layer == nil) {
    return nullptr;
  }
  if (device == nullptr) {
    if (layer.device != nil) {
      device = MetalDevice::MakeFrom(layer.device);
    } else {
      device = MetalDevice::Make();
    }
  }
  if (device == nullptr) {
    return nullptr;
  }
  if (layer.device == nil) {
    layer.device = device->metalDevice();
  }
  ApplyColorSpace(layer, colorSpace);
  return std::shared_ptr<MetalWindow>(
      new MetalWindow(device, layer, std::move(colorSpace), vsyncEnabled));
}

std::shared_ptr<MetalWindow> MetalWindow::MakeFrom(MTKView* view,
                                                   std::shared_ptr<ColorSpace> colorSpace,
                                                   bool vsyncEnabled) {
  if (view == nil || ![NSThread isMainThread]) {
    return nullptr;
  }
  auto layer = static_cast<CAMetalLayer*>(view.layer);
  if (layer == nil) {
    return nullptr;
  }
  auto device = layer.device != nil ? MetalDevice::MakeFrom(layer.device) : MetalDevice::Make();
  if (device == nullptr) {
    return nullptr;
  }
  if (layer.device == nil) {
    layer.device = device->metalDevice();
  }
  ApplyColorSpace(layer, colorSpace);
  return std::shared_ptr<MetalWindow>(
      new MetalWindow(device, view, layer, std::move(colorSpace), vsyncEnabled));
}

static void ApplyVSync(CAMetalLayer* layer, bool vsyncEnabled) {
#if TARGET_OS_OSX
  // displaySyncEnabled only exists on macOS; on iOS/tvOS presentation is always synchronized to
  // the display and cannot be disabled, so vsync cannot be turned off there.
  layer.displaySyncEnabled = vsyncEnabled ? YES : NO;
#else
  (void)layer;
  (void)vsyncEnabled;
#endif
}

// Hold the layer and view weakly so the host can be destroyed before the window without leaving
// dangling pointers or forming a circular reference.
MetalWindow::MetalWindow(std::shared_ptr<Device> device, CAMetalLayer* layer,
                         std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled)
    : Window(std::move(device), std::move(colorSpace), vsyncEnabled) {
  ObjcInitWeak(&metalLayer, layer);
  ObjcInitWeak(&metalView, nil);
  ApplyVSync(layer, vsyncEnabled);
}

MetalWindow::MetalWindow(std::shared_ptr<Device> device, MTKView* view, CAMetalLayer* layer,
                         std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled)
    : Window(std::move(device), std::move(colorSpace), vsyncEnabled) {
  ObjcInitWeak(&metalLayer, layer);
  ObjcInitWeak(&metalView, view);
  viewBacked = true;
  ApplyVSync(layer, vsyncEnabled);
}

MetalWindow::~MetalWindow() {
  ObjcDestroyWeak(&metalView);
  ObjcDestroyWeak(&metalLayer);
}

std::shared_ptr<RenderTargetProxy> MetalWindow::onCreateRenderTarget(Context* context) {
  if (viewBacked && ![NSThread isMainThread]) {
    LOGE("MetalWindow: create the Surface for an MTKView on the main thread.");
    return nullptr;
  }
  auto view = ObjcRetainWeak<MTKView>(&metalView);
  auto layer = ObjcRetainWeak<CAMetalLayer>(&metalLayer);
  if (layer == nil || (viewBacked && (view == nil || view.layer != layer))) {
    [view release];
    [layer release];
    return nullptr;
  }
  if (view != nil) {
    layer.drawableSize = view.drawableSize;
  }
  auto drawableSize = layer.drawableSize;
  auto width = static_cast<int>(drawableSize.width);
  auto height = static_cast<int>(drawableSize.height);
  if (width <= 0 || height <= 0) {
    [view release];
    [layer release];
    return nullptr;
  }
  auto pixelFormat = MetalPixelFormatToPixelFormat(static_cast<unsigned>(layer.pixelFormat));
  auto proxy = std::make_shared<MetalDrawableProxy>(context, width, height, layer, pixelFormat);
  [view release];
  [layer release];
  return proxy;
}

bool MetalWindow::supportsReadback() const {
  // Reading back blits from the drawable texture, which requires sample/blit access.
  auto layer = ObjcRetainWeak<CAMetalLayer>(&metalLayer);
  if (layer == nil) {
    return false;
  }
  auto result = layer.framebufferOnly == NO;
  [layer release];
  return result;
}

}  // namespace tgfx
