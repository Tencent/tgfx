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

#include "base/TGFXTest.h"

#if defined(TGFX_USE_EGL)
#if defined(__APPLE__)
#include <CoreGraphics/CoreGraphics.h>
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#include "tgfx/core/Size.h"
#include "tgfx/gpu/opengl/egl/EGLDevice.h"
#include "tgfx/gpu/opengl/egl/EGLGlobals.h"
#include "tgfx/gpu/opengl/egl/EGLWindow.h"

namespace tgfx {

namespace {
#if defined(__APPLE__)
// SwiftShader on macOS only accepts a CALayer as the native window of an EGL window surface, so
// tests build one with the runtime instead of opening a real window.
EGLNativeWindowType MakeTestNativeWindow(int width, int height) {
  auto layerClass = reinterpret_cast<id>(objc_getClass("CALayer"));
  using ObjCMessage = id (*)(id, SEL);
  using ObjCMessageRect = void (*)(id, SEL, CGRect);
  using ObjCMessageDouble = void (*)(id, SEL, double);
  auto sendMessage = reinterpret_cast<ObjCMessage>(objc_msgSend);
  auto sendMessageRect = reinterpret_cast<ObjCMessageRect>(objc_msgSend);
  auto sendMessageDouble = reinterpret_cast<ObjCMessageDouble>(objc_msgSend);
  id layer = sendMessage(layerClass, sel_registerName("alloc"));
  layer = sendMessage(layer, sel_registerName("init"));
  auto rect = CGRectMake(0, 0, static_cast<CGFloat>(width), static_cast<CGFloat>(height));
  sendMessageRect(layer, sel_registerName("setFrame:"), rect);
  sendMessageDouble(layer, sel_registerName("setContentsScale:"), 1.0);
  return reinterpret_cast<EGLNativeWindowType>(layer);
}

void ReleaseTestNativeWindow(EGLNativeWindowType nativeWindow) {
  using ObjCMessageVoid = void (*)(id, SEL);
  auto sendMessageVoid = reinterpret_cast<ObjCMessageVoid>(objc_msgSend);
  sendMessageVoid(reinterpret_cast<id>(nativeWindow), sel_registerName("release"));
}
#else
EGLNativeWindowType MakeTestNativeWindow(int, int) {
  return nullptr;
}

void ReleaseTestNativeWindow(EGLNativeWindowType) {
}
#endif

// Returns the EGLConfig an EGLSurface was created from.
EGLConfig GetSurfaceConfig(EGLDisplay display, EGLSurface surface) {
  EGLint configID = 0;
  if (surface == nullptr ||
      eglQuerySurface(display, surface, EGL_CONFIG_ID, &configID) != EGL_TRUE) {
    return nullptr;
  }
  EGLint numConfigs = 0;
  EGLConfig configs[1] = {nullptr};
  const EGLint attributes[] = {EGL_CONFIG_ID, configID, EGL_NONE};
  eglChooseConfig(display, attributes, configs, 1, &numConfigs);
  return numConfigs > 0 ? configs[0] : nullptr;
}

ISize GetSurfaceSize(EGLDisplay display, EGLSurface surface) {
  ISize size = {0, 0};
  if (surface == nullptr) {
    return size;
  }
  eglQuerySurface(display, surface, EGL_WIDTH, &size.width);
  eglQuerySurface(display, surface, EGL_HEIGHT, &size.height);
  return size;
}
}  // namespace

// A window created from a shared device only owns its own EGLSurface, created from the device's
// EGLConfig, and the two windows of one device agree on the context they render with.
TGFX_TEST(EGLWindowTest, MakeFromSharedDeviceKeepsOwnSurface) {
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto globals = EGLGlobals::Get();
  ASSERT_NE(globals->display, nullptr);
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  auto nativeWindowA = MakeTestNativeWindow(64, 48);
  auto nativeWindowB = MakeTestNativeWindow(32, 16);
  auto windowA = EGLWindow::MakeFrom(nativeWindowA, device);
  auto windowB = EGLWindow::MakeFrom(nativeWindowB, device);
  ReleaseTestNativeWindow(nativeWindowA);
  ReleaseTestNativeWindow(nativeWindowB);
  ASSERT_NE(windowA, nullptr);
  ASSERT_NE(windowB, nullptr);
  EGLSurface windowSurfaceA = windowA->eglSurface;
  EGLSurface windowSurfaceB = windowB->eglSurface;
  ASSERT_NE(windowSurfaceA, nullptr);
  ASSERT_NE(windowSurfaceB, nullptr);
  EXPECT_NE(windowSurfaceA, windowSurfaceB);
  EXPECT_NE(windowSurfaceA, device->eglSurface);
  EXPECT_NE(windowSurfaceB, device->eglSurface);
  EXPECT_EQ(GetSurfaceConfig(globals->display, windowSurfaceA), device->eglConfig);
  EXPECT_EQ(GetSurfaceConfig(globals->display, windowSurfaceB), device->eglConfig);
  auto sizeA = GetSurfaceSize(globals->display, windowSurfaceA);
  auto sizeB = GetSurfaceSize(globals->display, windowSurfaceB);
  EXPECT_EQ(sizeA.width, 64);
  EXPECT_EQ(sizeA.height, 48);
  EXPECT_EQ(sizeB.width, 32);
  EXPECT_EQ(sizeB.height, 16);
  EXPECT_EQ(windowA->getDevice(), device);
  EXPECT_EQ(windowB->getDevice(), device);
}

// Making windows current must not swap the context of the device, so every window of one device
// renders with the same EGLContext.
TGFX_TEST(EGLWindowTest, MakeFromSharedDeviceSharesContext) {
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  auto window = EGLWindow::MakeFrom(nativeWindow, device);
  ReleaseTestNativeWindow(nativeWindow);
  ASSERT_NE(window, nullptr);
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  EXPECT_EQ(eglGetCurrentContext(), device->eglContext);
  EXPECT_EQ(GLDevice::Get(eglGetCurrentContext()), device);
  device->unlock();
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);
}

// Windows are the only owners of their surfaces: releasing them leaves the shared devices
// untouched.
TGFX_TEST(EGLWindowTest, MakeFromSharedDeviceSurvivesWindowDestroyed) {
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  auto eglContext = device->eglContext;
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  {
    auto window = EGLWindow::MakeFrom(nativeWindow, device);
    ReleaseTestNativeWindow(nativeWindow);
    ASSERT_NE(window, nullptr);
  }
  EXPECT_EQ(device->eglContext, eglContext);
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  device->unlock();
}

// A shared window can only come from an existing device and a real native window.
TGFX_TEST(EGLWindowTest, MakeFromSharedDeviceRejectsNullArguments) {
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  EXPECT_EQ(EGLWindow::MakeFrom(static_cast<EGLNativeWindowType>(nullptr), device), nullptr);
  std::shared_ptr<EGLDevice> nullDevice = {};
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  auto window = EGLWindow::MakeFrom(nativeWindow, nullDevice);
  ReleaseTestNativeWindow(nativeWindow);
  EXPECT_EQ(window, nullptr);
}

// The shared context overload keeps creating one device and context per window, because other
// callers rely on it.
TGFX_TEST(EGLWindowTest, MakeFromSharedContextCreatesIndependentDevice) {
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto shared = EGLDevice::MakeShared();
  ASSERT_NE(shared, nullptr);
  auto nativeWindowA = MakeTestNativeWindow(32, 32);
  auto windowA = EGLWindow::MakeFrom(nativeWindowA, shared->eglContext);
  ReleaseTestNativeWindow(nativeWindowA);
  ASSERT_NE(windowA, nullptr);
  auto nativeWindowB = MakeTestNativeWindow(32, 32);
  auto windowB = EGLWindow::MakeFrom(nativeWindowB, shared->eglContext);
  ReleaseTestNativeWindow(nativeWindowB);
  ASSERT_NE(windowB, nullptr);
  auto deviceA = std::static_pointer_cast<EGLDevice>(windowA->getDevice());
  auto deviceB = std::static_pointer_cast<EGLDevice>(windowB->getDevice());
  EXPECT_NE(deviceA, deviceB);
  EXPECT_NE(deviceA->eglContext, deviceB->eglContext);
  EXPECT_NE(deviceA->eglContext, shared->eglContext);
  EXPECT_EQ(deviceA->shareContext, shared->eglContext);
  EXPECT_EQ(deviceB->shareContext, shared->eglContext);
}

}  // namespace tgfx

#endif
