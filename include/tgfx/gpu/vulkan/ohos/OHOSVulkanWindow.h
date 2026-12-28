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

#ifdef __OHOS__

struct NativeWindow;
typedef struct NativeWindow OHNativeWindow;

namespace tgfx {

/**
 * OHOSVulkanWindow is a Vulkan window backed by an OpenHarmony OHNativeWindow.
 */
class OHOSVulkanWindow final : public VulkanWindow {
 public:
  /**
   * Creates a new Vulkan window from an OHOS NativeWindow. Returns nullptr if nativeWindow or
   * device is null, or if the Vulkan surface or swapchain cannot be created. Note: only sRGB
   * output is currently supported. The vsyncEnabled setting is fixed for the lifetime of the
   * window and defaults to true.
   *
   * The returned window holds its own reference to nativeWindow until the VkSurfaceKHR is
   * destroyed, which may happen after this VulkanWindow is released while pending GPU work drains.
   * The caller may release its own reference after this call returns.
   *
   * @param nativeWindow The OHOS native window to render into. Must not be null.
   * @param device The VulkanDevice used to create the surface and swapchain. Must not be null.
   * @param colorSpace The desired color space for the swapchain images. Defaults to sRGB when
   *        nullptr is passed.
   * @param vsyncEnabled Whether presentation is synchronized to the display's refresh rate. Fixed
   *        for the lifetime of the window. Defaults to true.
   * @return A new OHOSVulkanWindow, or nullptr if creation failed.
   */
  static std::shared_ptr<OHOSVulkanWindow> MakeFrom(
      OHNativeWindow* nativeWindow, std::shared_ptr<VulkanDevice> device,
      std::shared_ptr<ColorSpace> colorSpace = nullptr, bool vsyncEnabled = true);

 protected:
  bool onCreateSurface(SurfaceInfo& info) override;
  ISize onGetSurfaceSize() const override;

 private:
  explicit OHOSVulkanWindow(OHNativeWindow* nativeWindow, std::shared_ptr<VulkanDevice> device,
                            std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled);

  OHNativeWindow* nativeWindow = nullptr;
};

}  // namespace tgfx

#endif
