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

#include <optional>
#include "EGLDevice.h"
#include "tgfx/gpu/Window.h"

namespace tgfx {
class EGLWindow : public Window {
 public:
  /**
   * Returns an EGLWindow associated with current EGLSurface. Returns nullptr if there is no current
   * EGLSurface on the calling thread. For a device created by EGLDevice::MakeShared() the returned
   * window renders into the idle surface of that device, which does not exist when the display
   * supports surfaceless contexts, so it is not the window of the group that is being drawn: the
   * current surface does not say which window it belongs to. Draw into shared windows through
   * their lockContext() instead.
   */
  static std::shared_ptr<EGLWindow> Current();

  /**
   * Creates a new window from an EGL native window with specified shared context.
   * @param nativeWindow The native window to render into.
   * @param sharedContext An optional shared EGL context.
   * @param colorSpace An optional color space for rendering. If nullptr, the default sRGB is used.
   * @param vsyncEnabled Whether presentation is synchronized to the display's refresh rate. Fixed
   * for the lifetime of the window. Defaults to true.
   */
  static std::shared_ptr<EGLWindow> MakeFrom(EGLNativeWindowType nativeWindow,
                                             EGLContext sharedContext = nullptr,
                                             std::shared_ptr<ColorSpace> colorSpace = nullptr,
                                             bool vsyncEnabled = true);

  /**
   * Creates a new window from an EGL native window that renders with an existing device, so that
   * several windows share one EGLContext and one set of GPU resources. The window owns only its
   * own EGLSurface, which is created from the device's EGLConfig; the device and its context stay
   * owned by the caller. Use EGLDevice::MakeShared() to create the device. Draw through the window
   * with lockContext() and unlock(), so that the window's surface is the one the shared context
   * draws into and presents. Returns nullptr if nativeWindow or sharedDevice is null, if
   * sharedDevice was not created by EGLDevice::MakeShared() and therefore has no EGLConfig, or if
   * the window surface cannot be created.
   * @param nativeWindow The native window to render into.
   * @param sharedDevice The device all windows of the group render with.
   */
  static std::shared_ptr<EGLWindow> MakeFrom(EGLNativeWindowType nativeWindow,
                                             std::shared_ptr<EGLDevice> sharedDevice);

  /**
   * Locks the device with the surface of this window as the one its context draws into and
   * presents. Windows created from a shared device must be drawn through this method, because
   * Device::lockContext() makes the idle surface of the shared device current instead. The surface
   * is requested for the calling thread only, so windows of one device can be locked from several
   * threads: a thread that waits for the device still draws into its own window once it gets it.
   * For a window that owns its device this is the same as locking the device.
   */
  Context* lockContext() override;

  /**
   * Sets the presentation time for the next frame in microseconds. This is only applicable on
   * Android. The presentation time will be forwarded to the SurfaceTexture.getTimestamp() method.
   * If not specified, a system timestamp will be used by default.
   */
  void setPresentationTime(int64_t presentationTime);

  bool supportsReadback() const override {
    return true;
  }

  /**
   * Destroys the surface the window created from a shared device. Windows always live in a
   * std::shared_ptr, so this must stay public for the deleter to reach it.
   */
  ~EGLWindow() override;

 protected:
  std::shared_ptr<RenderTargetProxy> onCreateRenderTarget(Context* context) override;
  void onPresent(Context* context) override;

 private:
  EGLNativeWindowType nativeWindow = nullptr;
  // The surface this window created from a shared device. It is null when the window owns its
  // device and renders into the device's surface, which getEGLSurface() returns instead.
  EGLSurface eglSurface = nullptr;
  // Whether eglSurface was created by this window and must be destroyed with it.
  bool ownsSurface = false;
  std::optional<int64_t> presentationTime = std::nullopt;
  // eglSwapInterval requires the context to be current, which is only guaranteed at present time,
  // so the fixed vsync setting is applied once on the first present.
  bool swapIntervalApplied = false;

  explicit EGLWindow(std::shared_ptr<Device> device,
                     std::shared_ptr<ColorSpace> colorSpace = nullptr, bool vsyncEnabled = true);

  EGLSurface getEGLSurface() const;
};
}  // namespace tgfx
