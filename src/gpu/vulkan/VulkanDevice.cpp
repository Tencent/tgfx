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

#include "VulkanDevice.h"
#include <chrono>
#include <thread>
#include "VulkanGPU.h"
#include "tgfx/gpu/Context.h"

namespace tgfx {

std::shared_ptr<VulkanDevice> VulkanDevice::Make() {
  auto gpu = VulkanGPU::Make();
  if (!gpu) {
    return nullptr;
  }
  auto device = std::shared_ptr<VulkanDevice>(new VulkanDevice(std::move(gpu)));
  return device;
}

std::shared_ptr<VulkanDevice> VulkanDevice::MakeFrom(void* instance, void* physicalDevice,
                                                     void* device, void* queue,
                                                     uint32_t queueFamilyIndex) {
  auto gpu = VulkanGPU::MakeFrom(
      reinterpret_cast<VkInstance>(instance), reinterpret_cast<VkPhysicalDevice>(physicalDevice),
      reinterpret_cast<VkDevice>(device), reinterpret_cast<VkQueue>(queue), queueFamilyIndex);
  if (!gpu) {
    return nullptr;
  }
  auto vulkanDevice = std::shared_ptr<VulkanDevice>(new VulkanDevice(std::move(gpu)));
  return vulkanDevice;
}

VulkanDevice::VulkanDevice(std::unique_ptr<VulkanGPU> gpu) : Device(std::move(gpu)) {
}

VulkanDevice::~VulkanDevice() {
  {
    std::lock_guard<std::mutex> lock(locker);
    markContextLost();
    delete context;
    context = nullptr;
  }
  auto gpu = static_cast<VulkanGPU*>(_gpu);
  while (!gpu->releaseAll()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

bool VulkanDevice::canFlushLostCleanupWithoutContext() const {
  return true;
}

bool VulkanDevice::onLockContext() {
  // A lost VkDevice fails every submission; surface the loss once so lockContext() keeps returning
  // nullptr. The cached programs (whose pipelines can never run again) are dropped later, at the
  // next point that holds the lock: this call only marks the loss.
  auto* gpu = static_cast<VulkanGPU*>(_gpu);
  if (gpu->isContextLost()) {
    markContextLost();
    return false;
  }
  return Device::onLockContext();
}

}  // namespace tgfx
