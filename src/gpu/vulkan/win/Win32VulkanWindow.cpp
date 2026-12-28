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

#ifdef _WIN32

#include "tgfx/gpu/vulkan/win/Win32VulkanWindow.h"
#include <windows.h>
#include "core/utils/Log.h"
#include "gpu/vulkan/VulkanSurfaceInfo.h"
#include "gpu/vulkan/VulkanUtil.h"

namespace tgfx {

std::shared_ptr<Win32VulkanWindow> Win32VulkanWindow::MakeFrom(
    HWND hwnd, std::shared_ptr<VulkanDevice> device, std::shared_ptr<ColorSpace> colorSpace,
    bool vsyncEnabled, ReleaseProc releaseProc) {
  if (hwnd == nullptr || device == nullptr) {
    return nullptr;
  }
  auto window = std::shared_ptr<Win32VulkanWindow>(
      new Win32VulkanWindow(hwnd, std::move(device), std::move(colorSpace), vsyncEnabled));
  if (!window->initialize()) {
    return nullptr;
  }
  if (releaseProc != nullptr) {
    window->setReleaseProc([releaseProc, hwnd]() { releaseProc(hwnd); });
  }
  return window;
}

Win32VulkanWindow::Win32VulkanWindow(HWND hwnd, std::shared_ptr<VulkanDevice> device,
                                     std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled)
    : VulkanWindow(std::move(device), std::move(colorSpace), vsyncEnabled), hwnd(hwnd) {
}

bool Win32VulkanWindow::onCreateSurface(VulkanWindow::SurfaceInfo& info) {
  VkWin32SurfaceCreateInfoKHR surfaceInfo = {};
  surfaceInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
  surfaceInfo.hinstance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE));
  surfaceInfo.hwnd = hwnd;

  VkSurfaceKHR surface = VK_NULL_HANDLE;
  auto result = vkCreateWin32SurfaceKHR(info.instance, &surfaceInfo, nullptr, &surface);
  if (result != VK_SUCCESS) {
    LOGE("VulkanWindow: vkCreateWin32SurfaceKHR failed: %s", VkResultToString(result));
    return false;
  }
  info.surface = surface;
  return true;
}

ISize Win32VulkanWindow::onGetSurfaceSize() const {
  RECT rect = {};
  GetClientRect(hwnd, &rect);
  return {static_cast<int>(rect.right - rect.left), static_cast<int>(rect.bottom - rect.top)};
}

}  // namespace tgfx

#endif
