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

#include "tgfx/gpu/vulkan/VulkanWindow.h"
#include <algorithm>
#include <vector>
#include "core/utils/Log.h"
#include "gpu/vulkan/VulkanAPI.h"
#include "gpu/vulkan/VulkanGPU.h"
#include "gpu/vulkan/VulkanSurfaceInfo.h"
#include "gpu/vulkan/VulkanSwapchainProxy.h"
#include "gpu/vulkan/VulkanUtil.h"
#include "tgfx/gpu/vulkan/VulkanDevice.h"

namespace tgfx {

// Desired swapchain image usage; the TRANSFER bits are optional and dropped when unsupported.
static constexpr VkImageUsageFlags DesiredSwapchainUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                           VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

static std::vector<std::shared_ptr<VulkanSwapchainImageState>> CreateImageStates(VkDevice device,
                                                                                 size_t count) {
  std::vector<std::shared_ptr<VulkanSwapchainImageState>> states;
  states.reserve(count);
  VkSemaphoreCreateInfo semaphoreInfo = {};
  semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  for (size_t i = 0; i < count; i++) {
    auto state = std::make_shared<VulkanSwapchainImageState>();
    if (vkCreateSemaphore(device, &semaphoreInfo, nullptr, &state->presentSemaphore) !=
        VK_SUCCESS) {
      for (auto& createdState : states) {
        vkDestroySemaphore(device, createdState->presentSemaphore, nullptr);
      }
      return {};
    }
    states.push_back(std::move(state));
  }
  return states;
}

static void DestroyImageStates(VkDevice device,
                               std::vector<std::shared_ptr<VulkanSwapchainImageState>>& states) {
  for (auto& state : states) {
    if (state->presentSemaphore != VK_NULL_HANDLE) {
      vkDestroySemaphore(device, state->presentSemaphore, nullptr);
      state->presentSemaphore = VK_NULL_HANDLE;
    }
  }
  states.clear();
}

// Picks the swapchain present mode for the requested vsync setting. FIFO is guaranteed by the
// spec and used whenever vsync is enabled. When vsync is disabled, MAILBOX is preferred (tear-free,
// low latency) and IMMEDIATE is the fallback; if neither is advertised the code stays on FIFO so
// creation always succeeds.
static VkPresentModeKHR ChoosePresentMode(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
                                          bool vsyncEnabled) {
  if (vsyncEnabled) {
    return VK_PRESENT_MODE_FIFO_KHR;
  }
  uint32_t count = 0;
  if (vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &count, nullptr) !=
          VK_SUCCESS ||
      count == 0) {
    return VK_PRESENT_MODE_FIFO_KHR;
  }
  std::vector<VkPresentModeKHR> modes(count);
  if (vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &count, modes.data()) !=
      VK_SUCCESS) {
    return VK_PRESENT_MODE_FIFO_KHR;
  }
  modes.resize(count);
  bool hasMailbox = false;
  bool hasImmediate = false;
  for (auto mode : modes) {
    if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
      hasMailbox = true;
    } else if (mode == VK_PRESENT_MODE_IMMEDIATE_KHR) {
      hasImmediate = true;
    }
  }
  if (hasMailbox) {
    return VK_PRESENT_MODE_MAILBOX_KHR;
  }
  if (hasImmediate) {
    return VK_PRESENT_MODE_IMMEDIATE_KHR;
  }
  return VK_PRESENT_MODE_FIFO_KHR;
}

// Holds all Vulkan-specific handles and swapchain resources. Defined here (not in the header) so
// that vulkan.h is never required by downstream translation units that include VulkanWindow.h.
struct VulkanWindow::PlatformState : SurfaceInfo {
  VulkanGPU* gpu = nullptr;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  std::vector<VkImage> images;
  std::vector<std::shared_ptr<VulkanSwapchainImageState>> imageStates;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
  int width = 0;
  int height = 0;
  bool supportsReadback = false;
  std::shared_ptr<bool> outOfDate = std::make_shared<bool>(false);
  std::shared_ptr<uint64_t> generation = std::make_shared<uint64_t>(0);
  std::vector<std::weak_ptr<VulkanSwapchainProxy>> activeProxies;

  bool configure(bool vsync);
  VkExtent2D extentFor(const VulkanWindow& window, const VkSurfaceCapabilitiesKHR& caps) const;
  bool recreateSwapchain(VkDevice device, const VkSurfaceCapabilitiesKHR& capabilities,
                         const VkExtent2D& extent);
};

VulkanWindow::VulkanWindow(std::shared_ptr<VulkanDevice> device,
                           std::shared_ptr<ColorSpace> colorSpace, bool vsyncEnabled)
    : Window(std::move(device), std::move(colorSpace), vsyncEnabled),
      _platformState(std::make_unique<PlatformState>()) {
  if (_colorSpace && !_colorSpace->isSRGB()) {
    LOGI("VulkanWindow: only sRGB output is supported.");
  }
}

bool VulkanWindow::initialize() {
  auto context = _device->lockContext();
  if (!context) {
    return false;
  }
  auto& state = *_platformState;
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  state.instance = gpu->instance();
  state.gpu = gpu;
  bool success = gpu->extensions().swapchain && gpu->reclaimRetiredSwapchains() &&
                 !gpu->isContextLost() && onCreateSurface(state) && state.configure(_vsyncEnabled);
  if (success) {
    VkSurfaceCapabilitiesKHR caps = {};
    success = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu->physicalDevice(), state.surface,
                                                        &caps) == VK_SUCCESS;
    if (success) {
      state.supportsReadback =
          VulkanSupportsReadback(DesiredSwapchainUsage & caps.supportedUsageFlags);
      auto extent = state.extentFor(*this, caps);
      // A minimized window can create its first swapchain once it becomes visible.
      success =
          !extent.width || !extent.height || state.recreateSwapchain(gpu->device(), caps, extent);
    }
  }
  if (!success && state.surface != VK_NULL_HANDLE) {
    vkDestroySurfaceKHR(state.instance, state.surface, nullptr);
    state.surface = VK_NULL_HANDLE;
  }
  _device->unlock();
  if (!success && state.releaseProc) {
    state.releaseProc();
  }
  return success;
}

bool VulkanWindow::PlatformState::configure(bool vsync) {
  auto physical = gpu->physicalDevice();
  VkBool32 supported = VK_FALSE;
  if (vkGetPhysicalDeviceSurfaceSupportKHR(physical, gpu->graphicsQueueIndex(), surface,
                                           &supported) != VK_SUCCESS ||
      !supported) {
    return false;
  }
  uint32_t count = 0;
  if (vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr) != VK_SUCCESS ||
      count == 0) {
    return false;
  }
  std::vector<VkSurfaceFormatKHR> formats(count);
  if (vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data()) !=
          VK_SUCCESS ||
      count == 0) {
    return false;
  }
  formats.resize(count);
  auto chosen = formats.front();
  for (auto f : formats) {
    if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
      chosen = f;
      break;
    }
  }
  format = chosen.format == VK_FORMAT_UNDEFINED ? VK_FORMAT_B8G8R8A8_UNORM : chosen.format;
  colorSpace = chosen.colorSpace;
  presentMode = ChoosePresentMode(physical, surface, vsync);
  return true;
}

VkExtent2D VulkanWindow::PlatformState::extentFor(const VulkanWindow& window,
                                                  const VkSurfaceCapabilitiesKHR& caps) const {
  if (caps.currentExtent.width != UINT32_MAX) {
    return caps.currentExtent;
  }
  auto size = window.onGetSurfaceSize();
  if (size.width <= 0 || size.height <= 0) {
    return {};
  }
  return {std::clamp(static_cast<uint32_t>(size.width), caps.minImageExtent.width,
                     caps.maxImageExtent.width),
          std::clamp(static_cast<uint32_t>(size.height), caps.minImageExtent.height,
                     caps.maxImageExtent.height)};
}

void VulkanWindow::setReleaseProc(std::function<void()> proc) {
  _platformState->releaseProc = std::move(proc);
}

VulkanWindow::~VulkanWindow() {
  auto& state = *_platformState;
  if (state.surface != VK_NULL_HANDLE) {
    state.gpu->deferSwapchainRelease(state.swapchain, state.surface, std::move(state.imageStates),
                                     std::move(state.releaseProc), std::move(state.activeProxies));
  }
}

bool VulkanWindow::PlatformState::recreateSwapchain(VkDevice device,
                                                    const VkSurfaceCapabilitiesKHR& capabilities,
                                                    const VkExtent2D& extent) {
  if ((swapchain != VK_NULL_HANDLE && !gpu->drainForSwapchainChange()) || gpu->isContextLost()) {
    return false;
  }

  uint32_t imageCount = capabilities.minImageCount + 1;
  if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount) {
    imageCount = capabilities.maxImageCount;
  }
  VkImageUsageFlags imageUsage = DesiredSwapchainUsage & capabilities.supportedUsageFlags;
  if (!(imageUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
    return false;
  }

  VkSwapchainCreateInfoKHR swapchainInfo = {};
  swapchainInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  swapchainInfo.surface = surface;
  swapchainInfo.minImageCount = imageCount;
  swapchainInfo.imageFormat = format;
  swapchainInfo.imageColorSpace = colorSpace;
  swapchainInfo.imageExtent = extent;
  swapchainInfo.imageArrayLayers = 1;
  swapchainInfo.imageUsage = imageUsage;
  swapchainInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  swapchainInfo.preTransform = capabilities.currentTransform;
  for (auto alpha :
       {preferredAlpha, VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR}) {
    if (capabilities.supportedCompositeAlpha & alpha) {
      swapchainInfo.compositeAlpha = alpha;
      break;
    }
  }
  swapchainInfo.presentMode = presentMode;
  swapchainInfo.clipped = VK_TRUE;
  swapchainInfo.oldSwapchain = swapchain;

  VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
  auto result = vkCreateSwapchainKHR(device, &swapchainInfo, nullptr, &newSwapchain);
  if (swapchain != VK_NULL_HANDLE) {
    // Vulkan retires oldSwapchain even when creation of its replacement fails.
    DestroyImageStates(device, imageStates);
    vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = VK_NULL_HANDLE;
    images.clear();
    (*generation)++;
  }
  if (result != VK_SUCCESS) {
    LOGE("VulkanWindow: could not recreate swapchain: %s", VkResultToString(result));
    return false;
  }
  uint32_t newImageCount = 0;
  if (vkGetSwapchainImagesKHR(device, newSwapchain, &newImageCount, nullptr) != VK_SUCCESS ||
      newImageCount == 0) {
    vkDestroySwapchainKHR(device, newSwapchain, nullptr);
    return false;
  }
  std::vector<VkImage> newImages(newImageCount);
  if (vkGetSwapchainImagesKHR(device, newSwapchain, &newImageCount, newImages.data()) !=
      VK_SUCCESS) {
    vkDestroySwapchainKHR(device, newSwapchain, nullptr);
    return false;
  }
  auto newImageStates = CreateImageStates(device, newImages.size());
  if (newImageStates.size() != newImages.size()) {
    vkDestroySwapchainKHR(device, newSwapchain, nullptr);
    return false;
  }

  swapchain = newSwapchain;
  images = std::move(newImages);
  imageStates = std::move(newImageStates);
  width = static_cast<int>(extent.width);
  height = static_cast<int>(extent.height);
  supportsReadback = VulkanSupportsReadback(imageUsage);
  outOfDate = std::make_shared<bool>(false);
  return true;
}

std::shared_ptr<RenderTargetProxy> VulkanWindow::onCreateRenderTarget(Context* context) {
  auto vulkanGPU = static_cast<VulkanGPU*>(context->gpu());
  auto vkDevice = vulkanGPU->device();
  auto physicalDevice = vulkanGPU->physicalDevice();

  // Query current surface extent to detect resize.
  VkSurfaceCapabilitiesKHR capabilities = {};
  auto result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, _platformState->surface,
                                                          &capabilities);
  if (result != VK_SUCCESS) {
    LOGE("VulkanWindow: vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed: %s",
         VkResultToString(result));
    return nullptr;
  }
  auto extent = _platformState->extentFor(*this, capabilities);
  bool needsRebuild = (_platformState->swapchain == VK_NULL_HANDLE) || *_platformState->outOfDate ||
                      (static_cast<int>(extent.width) != _platformState->width) ||
                      (static_cast<int>(extent.height) != _platformState->height);
  if (needsRebuild) {
    auto& proxies = _platformState->activeProxies;
    bool hasPendingFrame = false;
    for (auto iterator = proxies.begin(); iterator != proxies.end();) {
      if (auto proxy = iterator->lock()) {
        hasPendingFrame = hasPendingFrame || proxy->hasPendingFrame();
        ++iterator;
      } else {
        iterator = proxies.erase(iterator);
      }
    }
    // Rebuild only when no proxy holds an acquired image.
    if (extent.width == 0 || extent.height == 0 || hasPendingFrame) {
      return nullptr;
    }
    if (!_platformState->recreateSwapchain(vkDevice, capabilities, extent)) {
      return nullptr;
    }
  }

  auto proxy = std::make_shared<VulkanSwapchainProxy>(
      context, vulkanGPU, _platformState->swapchain, _platformState->format, _platformState->width,
      _platformState->height, _platformState->images, _platformState->imageStates,
      _platformState->outOfDate, _platformState->generation);
  // Prune expired proxies.
  auto& proxies = _platformState->activeProxies;
  proxies.erase(std::remove_if(proxies.begin(), proxies.end(),
                               [](const auto& weakProxy) { return weakProxy.expired(); }),
                proxies.end());
  proxies.push_back(proxy);
  return proxy;
}

bool VulkanWindow::supportsReadback() const {
  return _platformState->supportsReadback;
}

}  // namespace tgfx
