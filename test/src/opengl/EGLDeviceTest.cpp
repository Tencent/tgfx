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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "base/TGFXTest.h"

#if defined(TGFX_USE_EGL)
#include "gpu/opengl/GLDefines.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/ImageInfo.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/opengl/egl/EGLDevice.h"
#include "tgfx/gpu/opengl/egl/EGLGlobals.h"

namespace tgfx {

namespace {
// Swaps the process-wide EGLGlobals for the lifetime of the scope so a test can emulate a display
// without a particular extension. Restores the built-in defaults on destruction.
class EGLGlobalsScope {
 public:
  explicit EGLGlobalsScope(const EGLGlobals* globals) {
    EGLGlobals::Set(globals);
  }

  ~EGLGlobalsScope() {
    EGLGlobals::Set(nullptr);
  }
};

// Returns an attribute of the config the device was created with.
bool GetConfigAttrib(EGLDisplay display, EGLConfig config, EGLint attribute, EGLint* value) {
  return eglGetConfigAttrib(display, config, attribute, value) == EGL_TRUE;
}
}  // namespace

// A shared device must not own any window surface: it is meant to be reused by many windows.
TGFX_TEST(EGLDeviceTest, MakeSharedKeepsNoWindowSurface) {
  auto globals = EGLGlobals::Get();
  ASSERT_NE(globals->display, nullptr);
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  EXPECT_NE(device->eglContext, nullptr);
  ASSERT_NE(device->eglConfig, nullptr);
  if (globals->surfacelessContextSupported) {
    EXPECT_EQ(device->eglSurface, nullptr);
  } else {
    ASSERT_NE(device->eglSurface, nullptr);
    EGLint width = 0;
    EGLint height = 0;
    eglQuerySurface(globals->display, device->eglSurface, EGL_WIDTH, &width);
    eglQuerySurface(globals->display, device->eglSurface, EGL_HEIGHT, &height);
    EXPECT_EQ(width, 1);
    EXPECT_EQ(height, 1);
  }
  auto context = device->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    device->unlock();
  }
}

// The config is handed to windows later, so it must be able to host a window surface and must
// match the window path's RGBA8888 plus 8-bit stencil.
TGFX_TEST(EGLDeviceTest, MakeSharedUsesWindowCompatibleConfig) {
  auto globals = EGLGlobals::Get();
  ASSERT_NE(globals->display, nullptr);
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  EGLint surfaceType = 0;
  EGLint redSize = 0;
  EGLint greenSize = 0;
  EGLint blueSize = 0;
  EGLint alphaSize = 0;
  EGLint stencilSize = 0;
  ASSERT_TRUE(GetConfigAttrib(globals->display, device->eglConfig, EGL_SURFACE_TYPE, &surfaceType));
  ASSERT_TRUE(GetConfigAttrib(globals->display, device->eglConfig, EGL_RED_SIZE, &redSize));
  ASSERT_TRUE(GetConfigAttrib(globals->display, device->eglConfig, EGL_GREEN_SIZE, &greenSize));
  ASSERT_TRUE(GetConfigAttrib(globals->display, device->eglConfig, EGL_BLUE_SIZE, &blueSize));
  ASSERT_TRUE(GetConfigAttrib(globals->display, device->eglConfig, EGL_ALPHA_SIZE, &alphaSize));
  ASSERT_TRUE(GetConfigAttrib(globals->display, device->eglConfig, EGL_STENCIL_SIZE, &stencilSize));
  EXPECT_NE((surfaceType & EGL_WINDOW_BIT), 0);
  EXPECT_EQ(redSize, 8);
  EXPECT_EQ(greenSize, 8);
  EXPECT_EQ(blueSize, 8);
  EXPECT_EQ(alphaSize, 8);
  EXPECT_EQ(stencilSize, 8);
}

// A shared device must be usable on its own: drawing must not depend on a window surface. Nothing
// is asserted while the device is locked: returning early would leave it locked, and destroying a
// locked device deadlocks.
TGFX_TEST(EGLDeviceTest, MakeSharedRendersWithoutWindow) {
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  auto context = device->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    constexpr int width = 4;
    constexpr int height = 4;
    auto surface = Surface::Make(context, width, height);
    EXPECT_NE(surface, nullptr);
    if (surface != nullptr) {
      surface->getCanvas()->clear(Color::Green());
      context->flushAndSubmit(true);
      auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
      uint8_t pixels[width * height * 4] = {};
      EXPECT_TRUE(surface->readPixels(info, pixels));
      EXPECT_EQ(pixels[0], 0);
      EXPECT_EQ(pixels[1], 255);
      EXPECT_EQ(pixels[2], 0);
      EXPECT_EQ(pixels[3], 255);
    }
    device->unlock();
  }
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);
}

// Without EGL_KHR_surfaceless_context the device keeps a 1x1 pbuffer as its idle current surface,
// and that surface must share the config of the context so that it can be made current.
TGFX_TEST(EGLDeviceTest, MakeSharedFallsBackToPbuffer) {
  auto globals = EGLGlobals::Get();
  ASSERT_NE(globals->display, nullptr);
  ASSERT_TRUE(globals->surfacelessContextSupported)
      << "The fallback is emulated by disabling the extension in EGLGlobals";
  EGLGlobals overridden = *globals;
  overridden.surfacelessContextSupported = false;
  std::shared_ptr<EGLDevice> device = nullptr;
  {
    EGLGlobalsScope scope(&overridden);
    device = EGLDevice::MakeShared();
  }
  ASSERT_NE(device, nullptr);
  ASSERT_NE(device->eglSurface, nullptr);
  ASSERT_NE(device->eglConfig, nullptr);
  EGLint width = 0;
  EGLint height = 0;
  eglQuerySurface(globals->display, device->eglSurface, EGL_WIDTH, &width);
  eglQuerySurface(globals->display, device->eglSurface, EGL_HEIGHT, &height);
  EXPECT_EQ(width, 1);
  EXPECT_EQ(height, 1);
  EGLint surfaceConfigID = 0;
  EGLint deviceConfigID = 0;
  eglQuerySurface(globals->display, device->eglSurface, EGL_CONFIG_ID, &surfaceConfigID);
  eglGetConfigAttrib(globals->display, device->eglConfig, EGL_CONFIG_ID, &deviceConfigID);
  EXPECT_EQ(surfaceConfigID, deviceConfigID);
  auto context = device->lockContext();
  EXPECT_NE(context, nullptr);
  if (context != nullptr) {
    device->unlock();
  }
}

// A GPU reset found after eglMakeCurrent() succeeded must not leave the lost context and its
// surface bound to the calling thread. Device::lockContext() does not call onUnlockContext() when
// onLockContext() fails, so the binding has to be restored before the lock is refused.
TGFX_TEST(EGLDeviceTest, GraphicsResetRestoresBinding) {
  auto device = EGLDevice::MakeShared();
  ASSERT_NE(device, nullptr);
  device->graphicsResetStatus = GL_GUILTY_CONTEXT_RESET;
  EXPECT_EQ(device->lockContext(), nullptr);
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);
  EXPECT_EQ(eglGetCurrentSurface(EGL_DRAW), EGL_NO_SURFACE);
  device->graphicsResetStatus = GL_NO_ERROR;
}

}  // namespace tgfx

#endif
