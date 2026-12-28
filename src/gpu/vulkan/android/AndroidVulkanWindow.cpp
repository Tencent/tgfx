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

#ifdef __ANDROID__

#include "tgfx/gpu/vulkan/android/AndroidVulkanWindow.h"
#include <android/native_window.h>
#include "core/utils/Log.h"
#include "gpu/vulkan/VulkanSurfaceInfo.h"
#include "gpu/vulkan/VulkanUtil.h"

namespace tgfx {

std::shared_ptr<AndroidVulkanWindow> AndroidVulkanWindow::MakeFrom(
    ANativeWindow* nativeWindow, std::shared_ptr<VulkanDevice> device,
    std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled) {
  if (nativeWindow == nullptr || device == nullptr) {
    return nullptr;
  }
  auto window = std::shared_ptr<AndroidVulkanWindow>(new AndroidVulkanWindow(
      nativeWindow, std::move(device), std::move(colorSpace), vsyncEnabled));
  if (!window->initialize()) {
    return nullptr;
  }
  return window;
}

AndroidVulkanWindow::AndroidVulkanWindow(ANativeWindow* nativeWindow,
                                         std::shared_ptr<VulkanDevice> device,
                                         std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled)
    : VulkanWindow(std::move(device), std::move(colorSpace), vsyncEnabled),
      nativeWindow(nativeWindow) {
}

bool AndroidVulkanWindow::onCreateSurface(VulkanWindow::SurfaceInfo& info) {
  VkAndroidSurfaceCreateInfoKHR surfaceInfo = {};
  surfaceInfo.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
  surfaceInfo.window = nativeWindow;

  // vkCreateAndroidSurfaceKHR retains nativeWindow for the lifetime of the VkSurfaceKHR, so no
  // explicit native reference or release callback is needed.
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  auto result = vkCreateAndroidSurfaceKHR(info.instance, &surfaceInfo, nullptr, &surface);
  if (result != VK_SUCCESS) {
    LOGE("VulkanWindow: vkCreateAndroidSurfaceKHR failed: %s", VkResultToString(result));
    return false;
  }
  info.surface = surface;
  info.preferredAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
  return true;
}

ISize AndroidVulkanWindow::onGetSurfaceSize() const {
  return {static_cast<int>(ANativeWindow_getWidth(nativeWindow)),
          static_cast<int>(ANativeWindow_getHeight(nativeWindow))};
}

}  // namespace tgfx

#endif
