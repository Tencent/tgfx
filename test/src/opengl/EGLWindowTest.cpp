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
#include <atomic>
#include <chrono>
#include <thread>
#include "gpu/opengl/GLDefines.h"
#include "gpu/opengl/GLInterface.h"
#include "gpu/opengl/egl/EGLGPU.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Size.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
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

// Returns the surface a locked context draws into, or nullptr when there is none.
EGLSurface GetCurrentDrawSurface() {
  auto surface = eglGetCurrentSurface(EGL_DRAW);
  return surface != EGL_NO_SURFACE ? surface : nullptr;
}

// Overrides EGLGlobals for the lifetime of the scope so a test can emulate a display without a
// particular extension. Restores the built-in defaults on destruction.
class EGLGlobalsScope {
 public:
  explicit EGLGlobalsScope(const EGLGlobals* globals) {
    EGLGlobals::Set(globals);
  }

  ~EGLGlobalsScope() {
    EGLGlobals::Set(nullptr);
  }
};

// Records the surface and context that were current when the window presented, which is where
// eglSwapBuffers() has to happen. Tests can build this window because the test target compiles
// with access to private members.
class PresentRecordingWindow : public EGLWindow {
 public:
  static std::shared_ptr<PresentRecordingWindow> MakeFrom(EGLNativeWindowType nativeWindow,
                                                          std::shared_ptr<EGLDevice> device) {
    auto eglSurface =
        EGLDevice::CreateWindowSurface(nativeWindow, device->eglConfig, device->colorSpace);
    if (eglSurface == nullptr) {
      return nullptr;
    }
    auto window = std::shared_ptr<PresentRecordingWindow>(new PresentRecordingWindow(device));
    window->nativeWindow = nativeWindow;
    window->eglSurface = eglSurface;
    window->ownsSurface = true;
    return window;
  }

  // Builds the window the way EGLWindow::MakeFrom(nativeWindow, sharedContext) does: the window
  // creates a device of its own and renders into the device's surface.
  static std::shared_ptr<PresentRecordingWindow> MakeFromSharedContext(
      EGLNativeWindowType nativeWindow, EGLContext sharedContext) {
    auto device = EGLDevice::MakeFrom(nativeWindow, sharedContext);
    if (device == nullptr) {
      return nullptr;
    }
    auto window = std::shared_ptr<PresentRecordingWindow>(new PresentRecordingWindow(device));
    window->nativeWindow = nativeWindow;
    return window;
  }

  void onPresent(Context* context) override {
    presented = true;
    presentedSurface = GetCurrentDrawSurface();
    presentedContext = eglGetCurrentContext();
    EGLWindow::onPresent(context);
  }

  bool presented = false;
  EGLSurface presentedSurface = nullptr;
  EGLContext presentedContext = nullptr;

 private:
  explicit PresentRecordingWindow(std::shared_ptr<EGLDevice> device)
      : EGLWindow(std::move(device), nullptr) {
  }
};

// What a thread saw when it locked a window while another thread was holding the window's device.
struct WindowLockProbe {
  std::shared_ptr<EGLWindow> window = nullptr;
  std::atomic<bool> started{false};
  bool locked = false;
  bool drawsIntoWindowSurface = false;
};

void LockWindowAndCheckSurface(WindowLockProbe* probe) {
  probe->started = true;
  auto context = probe->window->lockContext();
  probe->locked = context != nullptr;
  if (context == nullptr) {
    return;
  }
  probe->drawsIntoWindowSurface = GetCurrentDrawSurface() == probe->window->eglSurface;
  probe->window->unlock();
}

// A shared device that locks another device on the same thread while its own lock is still in
// progress. A device destroyed during a context loss does the same when it locks itself to release
// its resources. It is assembled the way EGLDevice::MakeShared() assembles a device because the
// test needs its own onLockContext(), and it needs EGL_KHR_surfaceless_context.
class NestingLockDevice : public EGLDevice {
 public:
  static std::shared_ptr<NestingLockDevice> Make(std::shared_ptr<EGLDevice> nestedDevice) {
    auto globals = EGLGlobals::Get();
    const EGLint attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    auto eglContext =
        eglCreateContext(globals->display, globals->windowConfig, EGL_NO_CONTEXT, attributes);
    if (eglContext == EGL_NO_CONTEXT) {
      return nullptr;
    }
    // Reading the GL version requires a current context.
    eglMakeCurrent(globals->display, EGL_NO_SURFACE, EGL_NO_SURFACE, eglContext);
    auto interface = GLInterface::GetNative();
    eglMakeCurrent(globals->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (interface == nullptr) {
      eglDestroyContext(globals->display, eglContext);
      return nullptr;
    }
    auto gpu = std::make_unique<EGLGPU>(std::move(interface), globals->display);
    auto device =
        std::shared_ptr<NestingLockDevice>(new NestingLockDevice(std::move(gpu), eglContext));
    device->eglDisplay = globals->display;
    device->eglContext = eglContext;
    device->eglConfig = globals->windowConfig;
    device->nestedDevice = std::move(nestedDevice);
    return device;
  }

  bool onLockContext() override {
    if (!EGLDevice::onLockContext()) {
      return false;
    }
    auto context = nestedDevice->lockContext();
    nestedLocked = context != nullptr;
    if (context != nullptr) {
      nestedSurface = GetCurrentDrawSurface();
      nestedDevice->unlock();
    }
    return true;
  }

  std::shared_ptr<EGLDevice> nestedDevice = nullptr;
  bool nestedLocked = false;
  EGLSurface nestedSurface = nullptr;

 private:
  NestingLockDevice(std::unique_ptr<GPU> gpu, void* nativeHandle)
      : EGLDevice(std::move(gpu), nativeHandle) {
  }
};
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
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    EXPECT_EQ(eglGetCurrentContext(), device->eglContext);
    EXPECT_EQ(GLDevice::Get(eglGetCurrentContext()), device);
    device->unlock();
  }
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
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    device->unlock();
  }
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

// A window from the shared context overload owns no surface: it renders into the window surface of
// the device it creates, that device cannot be shared with other windows, and the window releases
// the device with itself.
TGFX_TEST(EGLWindowTest, MakeFromSharedContextUsesDeviceSurface) {
  auto globals = EGLGlobals::Get();
  ASSERT_NE(globals->display, nullptr);
  auto nativeWindow = MakeTestNativeWindow(64, 48);
  if (nativeWindow == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto window = EGLWindow::MakeFrom(nativeWindow, nullptr);
  ASSERT_NE(window, nullptr);
  EXPECT_FALSE(window->ownsSurface);
  EXPECT_EQ(window->eglSurface, nullptr);
  auto device = std::static_pointer_cast<EGLDevice>(window->getDevice());
  ASSERT_NE(device, nullptr);
  ASSERT_NE(device->eglSurface, nullptr);
  EXPECT_EQ(window->getEGLSurface(), device->eglSurface);
  EXPECT_EQ(GetSurfaceConfig(globals->display, device->eglSurface), globals->windowConfig);
  auto size = GetSurfaceSize(globals->display, device->eglSurface);
  EXPECT_EQ(size.width, 64);
  EXPECT_EQ(size.height, 48);
  EXPECT_EQ(device->shareContext, nullptr);
  EXPECT_EQ(device->eglConfig, nullptr);
  auto otherNativeWindow = MakeTestNativeWindow(32, 32);
  EXPECT_EQ(EGLWindow::MakeFrom(otherNativeWindow, device), nullptr);
  ReleaseTestNativeWindow(otherNativeWindow);
  std::weak_ptr<EGLDevice> weakDevice = device;
  device = nullptr;
  window = nullptr;
  EXPECT_TRUE(weakDevice.expired());
  ReleaseTestNativeWindow(nativeWindow);
}

// Locking a window from the shared context overload, through its device as existing callers do or
// through the window, makes the device's window surface current, whatever shared windows were
// locked before or around it on the same thread.
TGFX_TEST(EGLWindowTest, MakeFromSharedContextLocksDeviceSurface) {
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  if (nativeWindow == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto sharedNativeWindow = MakeTestNativeWindow(16, 16);
  auto window = EGLWindow::MakeFrom(nativeWindow, nullptr);
  ASSERT_NE(window, nullptr);
  auto device = std::static_pointer_cast<EGLDevice>(window->getDevice());
  auto sharedDevice = EGLDevice::MakeShared();
  ASSERT_NE(sharedDevice, nullptr);
  auto sharedWindow = EGLWindow::MakeFrom(sharedNativeWindow, sharedDevice);
  ASSERT_NE(sharedWindow, nullptr);

  auto deviceContext = device->lockContext();
  EXPECT_NE(deviceContext, nullptr);
  if (deviceContext != nullptr) {
    EXPECT_EQ(GetCurrentDrawSurface(), device->eglSurface);
    EXPECT_EQ(eglGetCurrentContext(), device->eglContext);
    device->unlock();
  }
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);

  auto windowContext = window->lockContext();
  EXPECT_NE(windowContext, nullptr);
  if (windowContext != nullptr) {
    EXPECT_EQ(GetCurrentDrawSurface(), device->eglSurface);
    EXPECT_EQ(eglGetCurrentContext(), device->eglContext);
    window->unlock();
  }
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);

  auto sharedContext = sharedWindow->lockContext();
  EXPECT_NE(sharedContext, nullptr);
  if (sharedContext != nullptr) {
    sharedWindow->unlock();
  }
  auto reacquiredDeviceContext = device->lockContext();
  EXPECT_NE(reacquiredDeviceContext, nullptr);
  if (reacquiredDeviceContext != nullptr) {
    EXPECT_EQ(GetCurrentDrawSurface(), device->eglSurface);
    device->unlock();
  }

  auto outerSharedContext = sharedWindow->lockContext();
  EXPECT_NE(outerSharedContext, nullptr);
  if (outerSharedContext != nullptr) {
    auto nestedContext = device->lockContext();
    EXPECT_NE(nestedContext, nullptr);
    if (nestedContext != nullptr) {
      EXPECT_EQ(GetCurrentDrawSurface(), device->eglSurface);
      EXPECT_EQ(eglGetCurrentContext(), device->eglContext);
      device->unlock();
    }
    EXPECT_EQ(GetCurrentDrawSurface(), sharedWindow->eglSurface);
    EXPECT_EQ(eglGetCurrentContext(), sharedDevice->eglContext);
    sharedWindow->unlock();
  }
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);

  sharedWindow = nullptr;
  window = nullptr;
  device = nullptr;
  ReleaseTestNativeWindow(nativeWindow);
  ReleaseTestNativeWindow(sharedNativeWindow);
}

// A window from the shared context overload, locked through its device as existing callers do,
// draws into the device's window surface and presents that surface while the device is locked.
// Nothing is asserted while the device is locked: returning early would leave it locked, and
// destroying a locked device deadlocks.
TGFX_TEST(EGLWindowTest, MakeFromSharedContextPresentsDeviceSurface) {
  auto nativeWindow = MakeTestNativeWindow(48, 32);
  if (nativeWindow == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto window = PresentRecordingWindow::MakeFromSharedContext(nativeWindow, nullptr);
  ASSERT_NE(window, nullptr);
  auto device = std::static_pointer_cast<EGLDevice>(window->getDevice());
  auto context = device->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    auto surface = Surface::MakeFrom(context, window);
    EXPECT_NE(surface, nullptr);
    if (surface != nullptr) {
      EXPECT_EQ(surface->width(), 48);
      EXPECT_EQ(surface->height(), 32);
      surface->getCanvas()->clear(Color::Red());
      auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
      uint8_t pixel[4] = {};
      EXPECT_TRUE(surface->readPixels(info, pixel, 1, 1));
      EXPECT_EQ(pixel[0], 255);
      EXPECT_EQ(pixel[1], 0);
      EXPECT_EQ(pixel[2], 0);
      EXPECT_EQ(pixel[3], 255);
    }
    EXPECT_TRUE(window->presented);
    EXPECT_EQ(window->presentedSurface, device->eglSurface);
    EXPECT_EQ(window->presentedContext, device->eglContext);
    device->unlock();
  }
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);
  window = nullptr;
  device = nullptr;
  ReleaseTestNativeWindow(nativeWindow);
}

// While a device made by the shared context overload is locked, EGLWindow::Current() returns a
// window on that device that renders into its window surface. Once the device is unlocked nothing
// is current, and it returns nullptr.
TGFX_TEST(EGLWindowTest, CurrentReturnsWindowOfLockedDevice) {
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  if (nativeWindow == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto window = EGLWindow::MakeFrom(nativeWindow, nullptr);
  ASSERT_NE(window, nullptr);
  auto device = std::static_pointer_cast<EGLDevice>(window->getDevice());
  auto context = device->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    auto current = EGLWindow::Current();
    EXPECT_NE(current, nullptr);
    if (current != nullptr) {
      EXPECT_EQ(current->getDevice(), device);
      EXPECT_FALSE(current->ownsSurface);
      EXPECT_EQ(current->getEGLSurface(), device->eglSurface);
    }
    current = nullptr;
    device->unlock();
  }
  EXPECT_EQ(EGLWindow::Current(), nullptr);
  window = nullptr;
  device = nullptr;
  ReleaseTestNativeWindow(nativeWindow);
}

// EGLWindow::Current() cannot find the window of a shared device from the current surface: with
// surfaceless contexts nothing is current while the device is locked, and with a pbuffer idle
// surface it returns a window on the idle surface instead of the window being drawn.
TGFX_TEST(EGLWindowTest, CurrentDoesNotFindSharedWindows) {
  auto globals = EGLGlobals::Get();
  ASSERT_NE(globals->display, nullptr);
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  if (nativeWindow == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  ASSERT_TRUE(globals->surfacelessContextSupported)
      << "Both branches are emulated by overriding the extension support in EGLGlobals";
  for (int surfaceless = 1; surfaceless >= 0; --surfaceless) {
    EGLGlobals overridden = *globals;
    overridden.surfacelessContextSupported = surfaceless != 0;
    std::shared_ptr<EGLDevice> device = nullptr;
    std::shared_ptr<EGLWindow> window = nullptr;
    {
      EGLGlobalsScope scope(&overridden);
      device = EGLDevice::MakeShared();
      ASSERT_NE(device, nullptr);
      window = EGLWindow::MakeFrom(nativeWindow, device);
    }
    ASSERT_NE(window, nullptr);

    auto windowContext = window->lockContext();
    EXPECT_NE(windowContext, nullptr);
    if (windowContext != nullptr) {
      auto current = EGLWindow::Current();
      if (overridden.surfacelessContextSupported) {
        EXPECT_EQ(current, nullptr);
      } else {
        EXPECT_NE(current, nullptr);
        if (current != nullptr) {
          EXPECT_EQ(current->getDevice(), device);
          EXPECT_EQ(current->getEGLSurface(), device->eglSurface);
          EXPECT_NE(current->getEGLSurface(), window->eglSurface);
        }
      }
      current = nullptr;
      window->unlock();
    }
    EXPECT_EQ(EGLWindow::Current(), nullptr);

    auto idleContext = device->lockContext();
    EXPECT_NE(idleContext, nullptr);
    if (idleContext != nullptr) {
      auto current = EGLWindow::Current();
      if (overridden.surfacelessContextSupported) {
        EXPECT_EQ(current, nullptr);
      } else {
        EXPECT_NE(current, nullptr);
        if (current != nullptr) {
          EXPECT_EQ(current->getDevice(), device);
          EXPECT_NE(current->getEGLSurface(), window->eglSurface);
        }
      }
      current = nullptr;
      device->unlock();
    }
    window = nullptr;
    device = nullptr;
  }
  ReleaseTestNativeWindow(nativeWindow);
}

// A window locks its own surface, draws into it, presents it while the device is still locked and
// gives the device back on unlock. The surface is chosen before the lock, so a surface left current
// by another window of the group cannot receive the frame. Nothing is asserted while the device is
// locked: returning early would leave it locked, and destroying a locked device deadlocks.
TGFX_TEST(EGLWindowTest, LockDrawPresentUnlockOrder) {
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  auto nativeWindowA = MakeTestNativeWindow(32, 32);
  auto nativeWindowB = MakeTestNativeWindow(16, 16);
  auto windowA = PresentRecordingWindow::MakeFrom(nativeWindowA, device);
  auto windowB = EGLWindow::MakeFrom(nativeWindowB, device);
  ASSERT_NE(windowA, nullptr);
  ASSERT_NE(windowB, nullptr);
  auto contextB = windowB->lockContext();
  EXPECT_NE(contextB, nullptr);
  if (contextB != nullptr) {
    windowB->unlock();
  }
  auto context = windowA->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    EXPECT_EQ(GetCurrentDrawSurface(), windowA->eglSurface);
    auto surface = Surface::MakeFrom(context, windowA);
    EXPECT_NE(surface, nullptr);
    if (surface != nullptr) {
      surface->getCanvas()->clear(Color::Red());
      // Reading pixels back submits the frame, which also presents it, so the pixels come from the
      // window surface right before it is swapped.
      auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
      uint8_t pixel[4] = {};
      EXPECT_TRUE(surface->readPixels(info, pixel, 1, 1));
      EXPECT_EQ(pixel[0], 255);
      EXPECT_EQ(pixel[1], 0);
      EXPECT_EQ(pixel[2], 0);
      EXPECT_EQ(pixel[3], 255);
      EXPECT_TRUE(windowA->presented);
      EXPECT_EQ(windowA->presentedSurface, windowA->eglSurface);
      EXPECT_EQ(windowA->presentedContext, device->eglContext);
    }
    windowA->unlock();
  }
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);
  windowA = nullptr;
  windowB = nullptr;
  ReleaseTestNativeWindow(nativeWindowA);
  ReleaseTestNativeWindow(nativeWindowB);
}

// Without EGL_KHR_surfaceless_context the idle surface is a 1x1 pbuffer, and a window still draws
// into its own surface while it is locked.
TGFX_TEST(EGLWindowTest, LockContextBindsWindowSurfaceWithPbufferFallback) {
  auto globals = EGLGlobals::Get();
  ASSERT_NE(globals->display, nullptr);
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  ASSERT_TRUE(globals->surfacelessContextSupported)
      << "The fallback is emulated by disabling the extension in EGLGlobals";
  EGLGlobals overridden = *globals;
  overridden.surfacelessContextSupported = false;
  EGLGlobalsScope scope(&overridden);
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  ASSERT_NE(device->eglSurface, nullptr);
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  auto window = EGLWindow::MakeFrom(nativeWindow, device);
  ReleaseTestNativeWindow(nativeWindow);
  ASSERT_NE(window, nullptr);
  auto context = device->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    EXPECT_EQ(GetCurrentDrawSurface(), device->eglSurface);
    device->unlock();
  }
  auto windowContext = window->lockContext();
  EXPECT_NE(windowContext, nullptr);
  if (windowContext != nullptr) {
    EXPECT_EQ(GetCurrentDrawSurface(), window->eglSurface);
    EXPECT_NE(GetCurrentDrawSurface(), device->eglSurface);
    window->unlock();
  }
  auto idleContext = device->lockContext();
  EXPECT_NE(idleContext, nullptr);
  if (idleContext != nullptr) {
    EXPECT_EQ(GetCurrentDrawSurface(), device->eglSurface);
    device->unlock();
  }
}

// A window that waits for a device held by another thread still draws into its own surface once it
// gets the lock: unlocking the device on the holding thread must not change the surface the
// waiting thread asked for.
TGFX_TEST(EGLWindowTest, LockWaitingOnAnotherThreadKeepsWindowSurface) {
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  auto window = EGLWindow::MakeFrom(nativeWindow, device);
  ASSERT_NE(window, nullptr);
  auto context = device->lockContext();
  EXPECT_NE(context, nullptr);
  if (context == nullptr) {
    window = nullptr;
    device = nullptr;
    ReleaseTestNativeWindow(nativeWindow);
    return;
  }
  WindowLockProbe probe;
  probe.window = window;
  std::thread thread(LockWindowAndCheckSurface, &probe);
  while (!probe.started) {
    std::this_thread::yield();
  }
  // Gives the thread time to start waiting for the device, so that the unlock below happens while
  // it waits. If it is late, it simply finds the device unlocked and the test still holds.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  device->unlock();
  thread.join();
  EXPECT_TRUE(probe.locked);
  EXPECT_TRUE(probe.drawsIntoWindowSurface);
  probe.window = nullptr;
  window = nullptr;
  ReleaseTestNativeWindow(nativeWindow);
}

// A lock that fails because the device is lost must not leave the window surface behind, so the
// device still makes its idle surface current when it locks itself to release its resources.
TGFX_TEST(EGLWindowTest, FailedLockLeavesIdleSurface) {
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  auto window = EGLWindow::MakeFrom(nativeWindow, device);
  ASSERT_NE(window, nullptr);
  device->_contextLost = true;
  EXPECT_EQ(window->lockContext(), nullptr);
  // GLDevice::releaseAll() locks the device this way when the device is destroyed.
  EXPECT_TRUE(device->onLockContext());
  EXPECT_EQ(GetCurrentDrawSurface(), device->eglSurface);
  device->onUnlockContext();
  window = nullptr;
  ReleaseTestNativeWindow(nativeWindow);
}

// The window surface only applies to the lock it was requested for. Another device locked on the
// same thread before that lock returns, such as a device destroyed during a context loss that
// releases its resources, makes its own surface current, and the window keeps drawing into its
// own surface afterwards.
TGFX_TEST(EGLWindowTest, NestedDeviceLockUsesItsOwnSurface) {
  auto globals = EGLGlobals::Get();
  ASSERT_NE(globals->display, nullptr);
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  if (nativeWindow == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  ASSERT_TRUE(globals->surfacelessContextSupported)
      << "The nesting device is current without a surface while it is idle";
  auto nestedDevice = std::static_pointer_cast<EGLDevice>(GLDevice::Make());
  ASSERT_NE(nestedDevice, nullptr);
  ASSERT_NE(nestedDevice->eglSurface, nullptr);
  auto device = NestingLockDevice::Make(nestedDevice);
  ASSERT_NE(device, nullptr);
  auto window = EGLWindow::MakeFrom(nativeWindow, device);
  ASSERT_NE(window, nullptr);
  auto context = window->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    EXPECT_TRUE(device->nestedLocked);
    EXPECT_NE(device->nestedSurface, window->eglSurface);
    EXPECT_EQ(device->nestedSurface, nestedDevice->eglSurface);
    EXPECT_EQ(GetCurrentDrawSurface(), window->eglSurface);
    EXPECT_EQ(eglGetCurrentContext(), device->eglContext);
    window->unlock();
  }
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);
  window = nullptr;
  device = nullptr;
  nestedDevice = nullptr;
  ReleaseTestNativeWindow(nativeWindow);
}

// The surface of a shared window must not stay bound to the calling thread when the lock is
// refused because a GPU reset was found after eglMakeCurrent() succeeded.
TGFX_TEST(EGLWindowTest, GraphicsResetRestoresBinding) {
  if (MakeTestNativeWindow(1, 1) == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  auto window = EGLWindow::MakeFrom(nativeWindow, device);
  ASSERT_NE(window, nullptr);
  device->graphicsResetStatus = GL_GUILTY_CONTEXT_RESET;
  EXPECT_EQ(window->lockContext(), nullptr);
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);
  EXPECT_EQ(GetCurrentDrawSurface(), nullptr);
  device->graphicsResetStatus = GL_NO_ERROR;
  window = nullptr;
  device = nullptr;
  ReleaseTestNativeWindow(nativeWindow);
}

// EGLWindow::Current() builds a window that has no native window, so the member must start as
// nullptr instead of whatever the allocator returned.
TGFX_TEST(EGLWindowTest, CurrentWindowHasNoNativeWindow) {
  auto nativeWindow = MakeTestNativeWindow(32, 32);
  if (nativeWindow == nullptr) {
    GTEST_SKIP() << "No native window is available on this platform.";
  }
  auto window = EGLWindow::MakeFrom(nativeWindow, nullptr);
  ASSERT_NE(window, nullptr);
  auto device = std::static_pointer_cast<EGLDevice>(window->getDevice());
  auto context = device->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    auto current = EGLWindow::Current();
    EXPECT_NE(current, nullptr);
    if (current != nullptr) {
      EXPECT_EQ(current->nativeWindow, nullptr);
    }
    current = nullptr;
    device->unlock();
  }
  window = nullptr;
  device = nullptr;
  ReleaseTestNativeWindow(nativeWindow);
}

}  // namespace tgfx

#endif
