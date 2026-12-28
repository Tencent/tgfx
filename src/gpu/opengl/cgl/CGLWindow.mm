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

#include "tgfx/gpu/opengl/cgl/CGLWindow.h"
#import <Foundation/Foundation.h>
#include <thread>
#include "core/utils/Log.h"
#include "gpu/opengl/GLDefines.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "platform/apple/ObjcWeakReference.h"
#include "tgfx/gpu/Backend.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace tgfx {

static void ApplyWindowColorSpace(NSView* view, const std::shared_ptr<ColorSpace>& colorSpace) {
  if (view.window != nil && colorSpace != nullptr &&
      ColorSpace::Equals(colorSpace.get(), ColorSpace::DisplayP3().get())) {
    view.window.colorSpace = [NSColorSpace displayP3ColorSpace];
  }
}

std::shared_ptr<CGLWindow> CGLWindow::MakeFrom(NSView* view, CGLContextObj sharedContext,
                                               std::shared_ptr<ColorSpace> colorSpace,
                                               bool vsyncEnabled) {
  if (view == nil) {
    return nullptr;
  }
  auto device = GLDevice::Make(sharedContext);
  if (device == nullptr) {
    return nullptr;
  }
  if (colorSpace != nullptr && !ColorSpace::Equals(colorSpace.get(), ColorSpace::SRGB().get()) &&
      !ColorSpace::Equals(colorSpace.get(), ColorSpace::DisplayP3().get())) {
    LOGE("CGLWindow::MakeFrom() The specified ColorSpace is not supported on this platform. "
         "Rendering may have color inaccuracies.");
  }
  ApplyWindowColorSpace(view, colorSpace);
  return std::shared_ptr<CGLWindow>(
      new CGLWindow(device, view, std::move(colorSpace), vsyncEnabled));
}

CGLWindow::CGLWindow(std::shared_ptr<Device> device, NSView* nsView,
                     std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled)
    : Window(std::move(device), std::move(colorSpace), vsyncEnabled) {
  // Hold the view weakly so the host can be destroyed before the window without leaving dangling
  // pointers or forming a circular reference.
  ObjcInitWeak(&view, nsView);
  auto glContext = static_cast<CGLDevice*>(_device.get())->glContext;
  int interval = vsyncEnabled ? 1 : 0;
  [glContext setValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
}

CGLWindow::~CGLWindow() {
  auto glContext = static_cast<CGLDevice*>(_device.get())->glContext;
  [glContext setView:nil];
  ObjcDestroyWeak(&view);
}

std::shared_ptr<RenderTargetProxy> CGLWindow::onCreateRenderTarget(Context* context) {
  if (![NSThread isMainThread]) {
    LOGE("CGLWindow::onCreateRenderTarget() must be called on the main thread because it "
         "reads NSView geometry and binds the GL context to the view. Create the Surface on "
         "the main thread, then render on any thread.");
    return nullptr;
  }
  auto nsView = ObjcRetainWeak<NSView>(&view);
  if (nsView == nil) {
    return nullptr;
  }
  auto glContext = static_cast<CGLDevice*>(getDevice().get())->glContext;
  // AppKit may silently reset view.window.colorSpace when the window moves to a display whose
  // native gamut differs from the configured one. Reassert the color space before [glContext
  // update] reallocates the back buffer, otherwise the new buffer inherits the reset (native) color
  // space and pixels get tagged incorrectly.
  ApplyWindowColorSpace(nsView, _colorSpace);
  [glContext update];
  CGSize size = [nsView convertSizeToBacking:nsView.bounds.size];
  if (size.width <= 0 || size.height <= 0) {
    [nsView release];
    return nullptr;
  }
  [glContext setView:nsView];
  GLFrameBufferInfo frameBuffer = {};
  frameBuffer.id = 0;
  frameBuffer.format = GL_RGBA8;
  BackendRenderTarget renderTarget(frameBuffer, static_cast<int>(size.width),
                                   static_cast<int>(size.height));
  auto proxy = RenderTargetProxy::MakeFrom(context, renderTarget, ImageOrigin::BottomLeft);
  [nsView release];
  return proxy;
}

void CGLWindow::onPresent(Context*) {
  auto glContext = static_cast<CGLDevice*>(getDevice().get())->glContext;
  auto nsView = ObjcRetainWeak<NSView>(&view);
  if (nsView != nil) {
    [glContext flushBuffer];
    [nsView release];
  }
}
}  // namespace tgfx

#pragma clang diagnostic pop
