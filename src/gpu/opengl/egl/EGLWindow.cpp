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

#include "tgfx/gpu/opengl/egl/EGLWindow.h"

#if defined(__ANDROID__) || defined(ANDROID)
#include <android/native_window.h>
#elif defined(__OHOS__)
#include <native_window/external_window.h>
#elif defined(_WIN32)
#include <WinUser.h>
#endif
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include "core/utils/USE.h"
#include "gpu/proxies/RenderTargetProxy.h"

namespace tgfx {
std::shared_ptr<EGLWindow> EGLWindow::Current() {
  auto device = std::static_pointer_cast<EGLDevice>(GLDevice::Current());
  if (device == nullptr || device->eglSurface == nullptr) {
    return nullptr;
  }
  return std::shared_ptr<EGLWindow>(new EGLWindow(device, device->colorSpace));
}

std::shared_ptr<EGLWindow> EGLWindow::MakeFrom(EGLNativeWindowType nativeWindow,
                                               EGLContext sharedContext,
                                               std::shared_ptr<ColorSpace> colorSpace,
                                               bool vsyncEnabled) {
  if (!nativeWindow) {
    return nullptr;
  }
  auto device = EGLDevice::MakeFrom(nativeWindow, sharedContext, colorSpace);
  if (device == nullptr) {
    return nullptr;
  }
  auto eglWindow =
      std::shared_ptr<EGLWindow>(new EGLWindow(device, std::move(colorSpace), vsyncEnabled));
  eglWindow->nativeWindow = nativeWindow;
  return eglWindow;
}

std::shared_ptr<EGLWindow> EGLWindow::MakeFrom(EGLNativeWindowType nativeWindow,
                                               std::shared_ptr<EGLDevice> sharedDevice) {
  if (!nativeWindow || sharedDevice == nullptr) {
    return nullptr;
  }
  // The device must come from EGLDevice::MakeShared(); a device created for a single window has no
  // EGLConfig to create more surfaces from.
  if (sharedDevice->eglConfig == nullptr) {
    LOGE("EGLWindow::MakeFrom() The device was not created by EGLDevice::MakeShared().");
    return nullptr;
  }
  auto eglSurface = EGLDevice::CreateWindowSurface(nativeWindow, sharedDevice->eglConfig,
                                                   sharedDevice->colorSpace);
  if (eglSurface == nullptr) {
    LOGE("EGLWindow::MakeFrom() eglCreateWindowSurface error=%d", eglGetError());
    return nullptr;
  }
  auto eglWindow =
      std::shared_ptr<EGLWindow>(new EGLWindow(sharedDevice, sharedDevice->colorSpace));
  eglWindow->nativeWindow = nativeWindow;
  eglWindow->eglSurface = eglSurface;
  eglWindow->ownsSurface = true;
  return eglWindow;
}

EGLWindow::EGLWindow(std::shared_ptr<Device> device, std::shared_ptr<ColorSpace> colorSpace,
                     bool vsyncEnabled)
    : Window(std::move(device), std::move(colorSpace), vsyncEnabled) {
}

Context* EGLWindow::lockContext() {
  auto eglDevice = static_cast<EGLDevice*>(getDevice().get());
  if (eglDevice != nullptr) {
    // Every window of a shared device draws with the same context, so the surface has to be
    // chosen before the device is locked; the device restores its idle surface on unlock.
    eglDevice->setCurrentSurface(getEGLSurface());
  }
  return Window::lockContext();
}

EGLWindow::~EGLWindow() {
  if (!ownsSurface || eglSurface == nullptr) {
    return;
  }
  auto eglDevice = static_cast<EGLDevice*>(_device.get());
  eglDestroySurface(eglDevice->eglDisplay, eglSurface);
}

EGLSurface EGLWindow::getEGLSurface() const {
  auto eglDevice = static_cast<EGLDevice*>(_device.get());
  return eglSurface != nullptr ? eglSurface : eglDevice->eglSurface;
}

ISize GetNativeWindowSize(EGLNativeWindowType nativeWindow) {
  ISize size = {0, 0};
#if defined(__ANDROID__) || defined(ANDROID)
  size.width = ANativeWindow_getWidth(nativeWindow);
  size.height = ANativeWindow_getHeight(nativeWindow);
#elif defined(__OHOS__)
  OH_NativeWindow_NativeWindowHandleOpt(reinterpret_cast<OHNativeWindow*>(nativeWindow),
                                        GET_BUFFER_GEOMETRY, &size.height, &size.width);
#elif defined(_WIN32)
  RECT rect = {};
  GetClientRect(nativeWindow, &rect);
  size.width = static_cast<int>(rect.right - rect.left);
  size.height = static_cast<int>(rect.bottom - rect.top);
#else
  USE(nativeWindow);
#endif
  return size;
}

std::shared_ptr<RenderTargetProxy> EGLWindow::onCreateRenderTarget(Context* context) {
  auto eglDevice = static_cast<EGLDevice*>(getDevice().get());
  // Only a window that owns its device may resize the device's surface; the surface of a shared
  // device belongs to the group and is replaced by the window itself.
  if (nativeWindow && !ownsSurface) {
    if (!eglDevice->recreateSurfaceIfNeeded(nativeWindow)) {
      return nullptr;
    }
  }
  ISize size = {0, 0};
  if (nativeWindow) {
    // If the rendering size changes，eglQuerySurface() may give the wrong size on same platforms.
    size = GetNativeWindowSize(nativeWindow);
  }
  if (size.width <= 0 || size.height <= 0) {
    auto surface = getEGLSurface();
    eglQuerySurface(eglDevice->eglDisplay, surface, EGL_WIDTH, &size.width);
    eglQuerySurface(eglDevice->eglDisplay, surface, EGL_HEIGHT, &size.height);
  }
  if (size.width <= 0 || size.height <= 0) {
    return nullptr;
  }
  GLFrameBufferInfo frameBuffer = {};
  frameBuffer.id = 0;
  frameBuffer.format = GL_RGBA8;
  BackendRenderTarget renderTarget(frameBuffer, size.width, size.height);
  return RenderTargetProxy::MakeFrom(context, renderTarget, ImageOrigin::BottomLeft);
}

void EGLWindow::setPresentationTime(int64_t time) {
  presentationTime = time;
}

void EGLWindow::onPresent(Context*) {
  auto device = std::static_pointer_cast<EGLDevice>(getDevice());
  auto eglDisplay = device->eglDisplay;
  // eglSurface cannot be nullptr in EGLWindow.
  auto eglSurface = getEGLSurface();
  // The context is current here, so eglSwapInterval applies to this window's surface. The vsync
  // setting is fixed at creation, so apply it once on the first present.
  if (!swapIntervalApplied) {
    if (eglSwapInterval(eglDisplay, vsyncEnabled() ? 1 : 0)) {
      swapIntervalApplied = true;
    }
  }
  if (presentationTime.has_value()) {
    static auto eglPresentationTimeANDROID = reinterpret_cast<PFNEGLPRESENTATIONTIMEANDROIDPROC>(
        eglGetProcAddress("eglPresentationTimeANDROID"));
    if (eglPresentationTimeANDROID) {
      // egl uses nano seconds
      eglPresentationTimeANDROID(eglDisplay, eglSurface, *presentationTime * 1000);
      presentationTime = std::nullopt;
    }
  }
  eglSwapBuffers(eglDisplay, eglSurface);
}
}  // namespace tgfx
