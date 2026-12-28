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

#ifdef __ANDROID__

struct ANativeWindow;

namespace tgfx {

/**
 * AndroidVulkanWindow is a Vulkan window backed by an Android ANativeWindow.
 */
class AndroidVulkanWindow final : public VulkanWindow {
 public:
  /**
   * Creates a new Vulkan window from an Android ANativeWindow. Returns nullptr if nativeWindow or
   * device is null, or if the Vulkan surface or swapchain cannot be created. Note: only sRGB
   * output is currently supported; a non-sRGB colorSpace value is ignored with a warning. HDR /
   * Display-P3 support will be added later.
   *
   * The returned window retains its own reference to nativeWindow until the Vulkan surface is
   * destroyed, which may happen after the window is released while pending GPU work drains. The
   * caller may release its own reference after this call returns.
   *
   * @param nativeWindow The Android ANativeWindow to render into. Must not be null.
   * @param device The VulkanDevice used to create the surface and swapchain. Must not be null.
   * @param colorSpace The desired color space for the swapchain images. Defaults to sRGB when
   *        nullptr is passed.
   * @param vsyncEnabled Whether presentation is synchronized to the display's refresh rate. Fixed
   *        for the lifetime of the window. Defaults to true.
   * @return A new AndroidVulkanWindow, or nullptr if creation failed.
   */
  static std::shared_ptr<AndroidVulkanWindow> MakeFrom(
      ANativeWindow* nativeWindow, std::shared_ptr<VulkanDevice> device,
      std::shared_ptr<ColorSpace> colorSpace = nullptr, bool vsyncEnabled = true);

 protected:
  bool onCreateSurface(SurfaceInfo& info) override;
  ISize onGetSurfaceSize() const override;

 private:
  explicit AndroidVulkanWindow(ANativeWindow* nativeWindow, std::shared_ptr<VulkanDevice> device,
                               std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled);

  ANativeWindow* nativeWindow = nullptr;
};

}  // namespace tgfx

#endif
