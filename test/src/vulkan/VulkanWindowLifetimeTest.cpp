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

#include "gpu/vulkan/VulkanGPU.h"
#include "gpu/vulkan/VulkanSwapchainProxy.h"
#include "utils/TestUtils.h"
#ifdef _WIN32
#include <windows.h>
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/vulkan/VulkanWindow.h"
#endif

namespace tgfx {
#ifdef TGFX_TEST_ACCESS_PRIVATE
namespace {
// Exercise the retirement queue without a Vulkan loader or a native window.
struct RetirementHooks {
  RetirementHooks() {
    current = this;
    vkDeviceWaitIdle = WaitIdle;
    vkDestroySwapchainKHR = DestroySwapchain;
    vkDestroySurfaceKHR = DestroySurface;
  }

  ~RetirementHooks() {
    vkDestroySurfaceKHR = destroySurface;
    vkDestroySwapchainKHR = destroySwapchain;
    vkDeviceWaitIdle = waitIdle;
    current = nullptr;
  }

  static VKAPI_ATTR VkResult VKAPI_CALL WaitIdle(VkDevice) {
    return current->retry++ == 0 ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
  }

  static VKAPI_ATTR void VKAPI_CALL DestroySwapchain(VkDevice, VkSwapchainKHR handle,
                                                     const VkAllocationCallbacks*) {
    EXPECT_EQ(handle, current->swapchain);
    EXPECT_FALSE(current->owner.expired());
    current->released = true;
  }

  static VKAPI_ATTR void VKAPI_CALL DestroySurface(VkInstance, VkSurfaceKHR handle,
                                                   const VkAllocationCallbacks*) {
    EXPECT_EQ(handle, current->surface);
    EXPECT_TRUE(current->released);
    EXPECT_FALSE(current->owner.expired());
    current->destroyed = true;
  }

  static inline RetirementHooks* current = nullptr;
  PFN_vkDeviceWaitIdle waitIdle = vkDeviceWaitIdle;
  PFN_vkDestroySwapchainKHR destroySwapchain = vkDestroySwapchainKHR;
  PFN_vkDestroySurfaceKHR destroySurface = vkDestroySurfaceKHR;
  VkSwapchainKHR swapchain = reinterpret_cast<VkSwapchainKHR>(this);
  VkSurfaceKHR surface = reinterpret_cast<VkSurfaceKHR>(this);
  std::weak_ptr<int> owner = {};
  int retry = 0;
  bool released = false;
  bool destroyed = false;
};
}  // namespace

TGFX_TEST_PRIVATE(VulkanWindowLifetimeTest, RetainsOwnerUntilSurfaceDestroyedAcrossRetry) {
  RetirementHooks hooks;
  VulkanGPU gpu;
  auto owner = std::make_shared<int>(1);
  hooks.owner = owner;
  struct Probe final : VulkanSwapchainProxy {
    Probe()
        : VulkanSwapchainProxy(nullptr, nullptr, VK_NULL_HANDLE, VK_FORMAT_UNDEFINED, 1, 1, {}, {},
                               nullptr, std::make_shared<uint64_t>(0)) {
    }
    int discards = 0;
    void onDiscardFrame(Context*) override {
      ++discards;
    }
  };
  auto proxy = std::make_shared<Probe>();
  gpu.deferSwapchainRelease(hooks.swapchain, hooks.surface, {}, std::move(owner), {proxy});
  EXPECT_EQ(proxy->discards, 0);
  EXPECT_FALSE(gpu.reclaimRetiredSwapchains());
  EXPECT_EQ(proxy->discards, 1);
  EXPECT_FALSE(hooks.released);
  EXPECT_FALSE(hooks.owner.expired());
  EXPECT_TRUE(gpu.reclaimRetiredSwapchains());
  EXPECT_TRUE(hooks.destroyed);
  EXPECT_TRUE(hooks.owner.expired());
  EXPECT_TRUE(gpu.reclaimRetiredSwapchains());
  EXPECT_EQ(hooks.retry, 2);
  EXPECT_EQ(proxy->discards, 1);
}
#endif

#ifdef _WIN32
namespace {
struct TestHost {
  HWND handle = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);

  ~TestHost() {
    if (handle) {
      EXPECT_EQ(GetWindowThreadProcessId(handle, nullptr), GetCurrentThreadId());
      DestroyWindow(handle);
    }
  }
};
}  // namespace

TGFX_TEST(VulkanWindowLifetimeTest, RetiringOneWindowLeavesSiblingUsable) {
  auto device = VulkanDevice::Make();
  if (!device) {
    GTEST_SKIP() << "Vulkan device unavailable";
  }
  auto first = std::make_shared<TestHost>();
  auto second = std::make_shared<TestHost>();
  ASSERT_NE(first->handle, nullptr);
  ASSERT_NE(second->handle, nullptr);
  auto a = VulkanWindow::MakeFrom(first->handle, device, nullptr, true, first);
  auto b = VulkanWindow::MakeFrom(second->handle, device, nullptr, true, second);
  if (!a || !b) {
    GTEST_SKIP() << "Win32 Vulkan presentation unavailable";
  }
  std::weak_ptr<TestHost> firstHost = first;
  std::weak_ptr<TestHost> secondHost = second;
  first.reset();
  second.reset();
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::MakeFrom(context, a);
  EXPECT_NE(surface, nullptr);
  if (surface) {
    surface->getCanvas()->clear(Color::Red());
    EXPECT_TRUE(context->flushAndSubmit(true));
  }
  surface.reset();
  a.reset();
  EXPECT_FALSE(firstHost.expired());
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  EXPECT_TRUE(gpu->reclaimRetiredSwapchains());
  EXPECT_TRUE(firstHost.expired());
  EXPECT_FALSE(secondHost.expired());
  surface = Surface::MakeFrom(context, b);
  EXPECT_NE(surface, nullptr);
  if (surface) {
    surface->getCanvas()->clear(Color::Blue());
    EXPECT_TRUE(context->flushAndSubmit(true));
  }
  surface.reset();
  b.reset();
  EXPECT_TRUE(gpu->reclaimRetiredSwapchains());
  EXPECT_TRUE(secondHost.expired());
  device->unlock();
}
#endif
}  // namespace tgfx
