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

#ifdef __OHOS__

#include "tgfx/gpu/vulkan/ohos/OHOSVulkanWindow.h"
#include <native_window/external_window.h>
#include "core/utils/Log.h"
#include "gpu/vulkan/VulkanSurfaceInfo.h"
#include "gpu/vulkan/VulkanUtil.h"

namespace tgfx {

std::shared_ptr<OHOSVulkanWindow> OHOSVulkanWindow::MakeFrom(OHNativeWindow* nativeWindow,
                                                             std::shared_ptr<VulkanDevice> device,
                                                             std::shared_ptr<ColorSpace> colorSpace,
                                                             bool vsyncEnabled) {
  if (nativeWindow == nullptr || device == nullptr) {
    return nullptr;
  }
  auto window = std::shared_ptr<OHOSVulkanWindow>(
      new OHOSVulkanWindow(nativeWindow, std::move(device), std::move(colorSpace), vsyncEnabled));
  if (!window->initialize()) {
    return nullptr;
  }
  return window;
}

OHOSVulkanWindow::OHOSVulkanWindow(OHNativeWindow* nativeWindow,
                                   std::shared_ptr<VulkanDevice> device,
                                   std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled)
    : VulkanWindow(std::move(device), std::move(colorSpace), vsyncEnabled),
      nativeWindow(nativeWindow) {
}

bool OHOSVulkanWindow::onCreateSurface(VulkanWindow::SurfaceInfo& info) {
  VkSurfaceCreateInfoOHOS surfaceInfo = {};
  surfaceInfo.sType = VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_OHOS;
  surfaceInfo.window = nativeWindow;

  // volk does not include OHOS surface support, so load vkCreateSurfaceOHOS manually.
  auto createSurfaceOHOS = reinterpret_cast<PFN_vkCreateSurfaceOHOS>(
      vkGetInstanceProcAddr(info.instance, "vkCreateSurfaceOHOS"));
  if (createSurfaceOHOS == nullptr) {
    LOGE("VulkanWindow: vkCreateSurfaceOHOS not available.");
    return false;
  }
  if (OH_NativeWindow_NativeObjectReference(nativeWindow) != 0) {
    LOGE("VulkanWindow: could not retain the OHOS native window.");
    return false;
  }
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  auto result = createSurfaceOHOS(info.instance, &surfaceInfo, nullptr, &surface);
  if (result != VK_SUCCESS) {
    LOGE("VulkanWindow: vkCreateSurfaceOHOS failed: %s", VkResultToString(result));
    OH_NativeWindow_NativeObjectUnreference(nativeWindow);
    return false;
  }
  info.surface = surface;
  info.preferredAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
  info.releaseProc = [window = nativeWindow]() { OH_NativeWindow_NativeObjectUnreference(window); };
  return true;
}

ISize OHOSVulkanWindow::onGetSurfaceSize() const {
  ISize size = {0, 0};
  OH_NativeWindow_NativeWindowHandleOpt(nativeWindow, GET_BUFFER_GEOMETRY, &size.height,
                                        &size.width);
  return size;
}

}  // namespace tgfx

#endif
