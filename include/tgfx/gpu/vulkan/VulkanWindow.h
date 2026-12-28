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

#include <memory>
#include "tgfx/core/ColorSpace.h"
#include "tgfx/gpu/Window.h"
#include "tgfx/gpu/vulkan/VulkanDevice.h"

#ifdef _WIN32
struct HWND__;
typedef HWND__* HWND;
#endif

#ifdef __OHOS__
struct NativeWindow;
typedef struct NativeWindow OHNativeWindow;
#endif

#ifdef __ANDROID__
struct ANativeWindow;
#endif

namespace tgfx {

/**
 * VulkanWindow manages a VkSurfaceKHR and VkSwapchainKHR for presenting rendered content to a
 * platform window.
 */
class VulkanWindow : public Window {
 public:
#ifdef _WIN32
  /**
   * Creates a VulkanWindow from a Win32 window handle. Returns nullptr if the Vulkan surface or
   * swapchain cannot be created. Note: only sRGB output is currently supported. The colorSpace
   * parameter is accepted for forward compatibility but non-sRGB values are ignored with a warning.
   * HDR / Display-P3 support will be added in a follow-up. The vsyncEnabled setting is fixed for
   * the lifetime of the window and defaults to true.
   *
   * The caller must keep the HWND valid through deferred swapchain and surface destruction.
   * An optional host can own the HWND until then. It must not retain the Window or Device.
   * Its deleter must dispatch thread-affine cleanup to the owning thread.
   */
  static std::shared_ptr<VulkanWindow> MakeFrom(HWND hwnd, std::shared_ptr<VulkanDevice> device,
                                                std::shared_ptr<ColorSpace> colorSpace = nullptr,
                                                bool vsyncEnabled = true);

  static std::shared_ptr<VulkanWindow> MakeFrom(HWND hwnd, std::shared_ptr<VulkanDevice> device,
                                                std::shared_ptr<ColorSpace> colorSpace,
                                                bool vsyncEnabled,
                                                std::shared_ptr<void> host);
#endif

#ifdef __OHOS__
  /**
   * Creates a VulkanWindow from an OHOS NativeWindow. Returns nullptr if the Vulkan surface or
   * swapchain cannot be created. Note: only sRGB output is currently supported. The vsyncEnabled
   * setting is fixed for the lifetime of the window and defaults to true.
   *
   * The returned window holds its own reference to nativeWindow until the VkSurfaceKHR is
   * destroyed, which may happen after this VulkanWindow is released while pending GPU work drains.
   * The caller may release its own reference after this call returns.
   */
  static std::shared_ptr<VulkanWindow> MakeFrom(OHNativeWindow* nativeWindow,
                                                std::shared_ptr<VulkanDevice> device,
                                                std::shared_ptr<ColorSpace> colorSpace = nullptr,
                                                bool vsyncEnabled = true);
#endif

#ifdef __ANDROID__
  /**
   * Creates a VulkanWindow from an Android ANativeWindow. Returns nullptr if the Vulkan surface or
   * swapchain cannot be created. Note: only sRGB output is currently supported; a non-sRGB
   * colorSpace value is ignored with a warning. HDR / Display-P3 support will be added later.
   * @param nativeWindow The Android ANativeWindow to render into. Returns nullptr if null.
   * @param device The VulkanDevice used to create the surface and swapchain. Returns nullptr if
   * null.
   * @param colorSpace The desired color space for the swapchain images. Defaults to sRGB when
   * nullptr is passed.
   * @param vsyncEnabled Whether presentation is synchronized to the display's refresh rate. Fixed
   * for the lifetime of the window. Defaults to true.
   */
  static std::shared_ptr<VulkanWindow> MakeFrom(ANativeWindow* nativeWindow,
                                                std::shared_ptr<VulkanDevice> device,
                                                std::shared_ptr<ColorSpace> colorSpace = nullptr,
                                                bool vsyncEnabled = true);
#endif

  ~VulkanWindow() override;

  bool supportsReadback() const override;

 protected:
  std::shared_ptr<RenderTargetProxy> onCreateRenderTarget(Context* context) override;

 private:
  // PImpl: all Vulkan handles and swapchain state live in PlatformState (defined in .cpp) to avoid
  // exposing vulkan.h in this public header. This also sidesteps the 32-bit portability issue where
  // non-dispatchable Vulkan handles (uint64_t) cannot safely round-trip through void*.
  struct PlatformState;

  explicit VulkanWindow(std::shared_ptr<Device> device, std::unique_ptr<PlatformState> state,
                        std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled);

  std::unique_ptr<PlatformState> _platformState;
};

}  // namespace tgfx
