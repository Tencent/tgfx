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

#pragma once

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "tgfx/gpu/opengl/GLDevice.h"

#ifdef None
#undef None
#endif
#ifdef Always
#undef Always
#endif

namespace tgfx {
class ColorSpace;
class EGLDevice : public GLDevice {
 public:
  /**
   * Creates an EGLDevice with the existing EGLDisplay, EGLSurface, and EGLContext. If adopted is
   * true, the EGLDevice will take ownership of the EGLDisplay, EGLSurface, and EGLContext and
   * destroy them when the EGLDevice is destroyed. The caller should not destroy the EGLDisplay,
   * EGLSurface, and EGLContext in this case.
   */
  static std::shared_ptr<EGLDevice> MakeFrom(EGLDisplay eglDisplay, EGLSurface eglSurface,
                                             EGLContext eglContext, bool adopted = false,
                                             std::shared_ptr<ColorSpace> colorSpace = nullptr);

  /**
   * Creates a device that is not bound to any window, so that several windows can share one
   * EGLContext and one set of GPU resources. The device uses the same EGLConfig as the window
   * path, and keeps a 1x1 pbuffer as its idle surface when the display does not support the
   * EGL_KHR_surfaceless_context extension. Returns nullptr if the EGL context cannot be created.
   * @param colorSpace An optional color space for rendering. If nullptr, the default sRGB is used.
   */
  static std::shared_ptr<EGLDevice> MakeShared(std::shared_ptr<ColorSpace> colorSpace = nullptr);

  ~EGLDevice() override;

  bool sharableWith(void* nativeHandle) const override;

 protected:
  bool onLockContext() override;
  void onUnlockContext() override;

 private:
  EGLDisplay eglDisplay = nullptr;
  // The idle surface: the 1x1 pbuffer, or EGL_NO_SURFACE when the display supports surfaceless
  // contexts. The device is the current one only while no window of a shared device is locked.
  EGLSurface eglSurface = nullptr;
  // The surface the next lockContext() makes current. It is eglSurface until a window of a shared
  // device binds its own surface through setCurrentSurface().
  EGLSurface currentEglSurface = nullptr;
  EGLContext eglContext = nullptr;
  EGLContext shareContext = nullptr;
  // The config the context was created with. Surfaces made current with this context must come
  // from it, so windows created from a shared device need to know it.
  EGLConfig eglConfig = nullptr;

  EGLDisplay oldEglDisplay = nullptr;
  EGLContext oldEglContext = nullptr;
  EGLSurface oldEglReadSurface = nullptr;
  EGLSurface oldEglDrawSurface = nullptr;
  std::shared_ptr<ColorSpace> colorSpace = nullptr;
  unsigned graphicsResetStatus = 0;  // GL_NO_ERROR

  static std::shared_ptr<EGLDevice> MakeFrom(EGLNativeWindowType nativeWindow,
                                             EGLContext sharedContext = nullptr,
                                             std::shared_ptr<ColorSpace> colorSpace = nullptr);

  static std::shared_ptr<EGLDevice> Wrap(EGLDisplay eglDisplay, EGLSurface eglSurface,
                                         EGLContext eglContext, EGLContext shareContext,
                                         bool externallyOwned,
                                         std::shared_ptr<ColorSpace> colorSpace = nullptr);

  EGLDevice(std::unique_ptr<GPU> gpu, void* nativeHandle,
            std::shared_ptr<ColorSpace> colorSpace = nullptr);

  bool recreateSurfaceIfNeeded(EGLNativeWindowType nativeWindow);

  void handleContextLost();

  bool checkGraphicsResetStatus();

  /**
   * Creates a window surface from the given config, adding the surface attributes the color space
   * requires. Returns EGL_NO_SURFACE on failure.
   */
  static EGLSurface CreateWindowSurface(EGLNativeWindowType nativeWindow, EGLConfig eglConfig,
                                        const std::shared_ptr<ColorSpace>& colorSpace);

  /**
   * Sets the surface the next lockContext() makes current, so that a window of a shared device can
   * draw into its own surface. Must be called before the lock is acquired: only the surface that
   * is current at lock time is guaranteed to stay the draw target until unlock().
   */
  void setCurrentSurface(EGLSurface surface);

  /**
   * Restores the idle surface as the one the next lockContext() makes current.
   */
  void resetCurrentSurface();

  friend class GLDevice;

  friend class EGLWindow;
};
}  // namespace tgfx
