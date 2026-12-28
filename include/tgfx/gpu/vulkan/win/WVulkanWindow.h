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

#include "tgfx/gpu/vulkan/VulkanWindow.h"

#ifdef _WIN32

struct HWND__;
typedef HWND__* HWND;

namespace tgfx {

/**
 * WVulkanWindow is a Vulkan window backed by a Win32 HWND.
 */
class WVulkanWindow final : public VulkanWindow {
 public:
  using ReleaseProc = void (*)(HWND);

  /**
   * Creates a new Vulkan window from a Win32 HWND. Returns nullptr if hwnd or device is null, or
   * if the Vulkan surface or swapchain cannot be created. Note: only sRGB output is currently
   * supported. The colorSpace parameter is accepted for forward compatibility but non-sRGB values
   * are ignored with a warning. HDR / Display-P3 support will be added in a follow-up. The
   * vsyncEnabled setting is fixed for the lifetime of the window and defaults to true.
   *
   * On success, the caller must keep the HWND valid through deferred swapchain and surface
   * destruction. If releaseProc is non-null, it is invoked with hwnd after that destruction, which
   * may happen after the window is released while pending GPU work drains. The callback may be
   * invoked on any thread, so the caller is responsible for dispatching thread-affine cleanup. The
   * callback must not block or reenter the device. It is never called on creation failure.
   *
   * @param hwnd The Win32 window handle to render into. Must not be null.
   * @param device The VulkanDevice used to create the surface and swapchain. Must not be null.
   * @param colorSpace The desired color space for the swapchain images. Defaults to sRGB when
   *        nullptr is passed.
   * @param vsyncEnabled Whether presentation is synchronized to the display's refresh rate. Fixed
   *        for the lifetime of the window. Defaults to true.
   * @param releaseProc Optional callback invoked with hwnd once the window no longer needs it.
   *        Defaults to nullptr.
   * @return A new WVulkanWindow, or nullptr if creation failed.
   */
  static std::shared_ptr<WVulkanWindow> MakeFrom(HWND hwnd, std::shared_ptr<VulkanDevice> device,
                                                 std::shared_ptr<ColorSpace> colorSpace = nullptr,
                                                 bool vsyncEnabled = true,
                                                 ReleaseProc releaseProc = nullptr);

 protected:
  bool onCreateSurface(SurfaceInfo& info) override;
  ISize onGetSurfaceSize() const override;

 private:
  explicit WVulkanWindow(HWND hwnd, std::shared_ptr<VulkanDevice> device,
                         std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled);

  HWND hwnd = nullptr;
};

}  // namespace tgfx

#endif
