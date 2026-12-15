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

#include <cstdint>
#include <memory>
#include "tgfx/gpu/Device.h"

namespace tgfx {

/**
 * VulkanDevice manages a VkInstance, VkPhysicalDevice, VkDevice, and VkQueue. It serves as the
 * primary entry point for creating a Vulkan rendering context.
 */
class VulkanDevice : public Device {
 public:
  /**
   * Creates a new VulkanDevice with default settings. Returns nullptr if Vulkan is not available on
   * the system (e.g., no Vulkan driver installed or required extensions are not supported), allowing
   * the caller to gracefully fall back to another GPU backend.
   */
  static std::shared_ptr<VulkanDevice> Make();

  /**
   * Creates a VulkanDevice that wraps externally created Vulkan handles. This enables interop
   * scenarios where the host application (e.g., XR runtimes, game engines) owns the Vulkan context.
   * The caller retains ownership of all passed handles. Keep them alive until close() succeeds or
   * the returned VulkanDevice has been destroyed. tgfx does not destroy the borrowed handles.
   * Returns nullptr if the handles are invalid or required extensions are not available.
   *
   * @param instance         A valid VkInstance (cast to void*).
   * @param physicalDevice   A valid VkPhysicalDevice (cast to void*).
   * @param device           A valid VkDevice (cast to void*).
   * @param queue            A valid VkQueue (cast to void*).
   * @param queueFamilyIndex The queue family index that the queue belongs to.
   */
  static std::shared_ptr<VulkanDevice> MakeFrom(void* instance, void* physicalDevice, void* device,
                                                void* queue, uint32_t queueFamilyIndex);

  /**
   * Stops accepting work and attempts to release GPU resources. Call without a locked Context,
   * after releasing windows, surfaces, recordings, and any unsubmitted command buffers and
   * encoders associated with this device. If the native device is borrowed, synchronize host
   * access to its queues during this call.
   *
   * Once close begins, lockContext() returns nullptr, even if close must be retried. If the GPU
   * cannot confirm that its work has ended, in-flight resources are retained. Keep the wrapper and
   * borrowed native handles alive and retry. Without a successful close, destruction waits until
   * it can safely release those resources and may block indefinitely.
   *
   * @return True if GPU resources have been released, including on repeated calls after success.
   */
  bool close();

  ~VulkanDevice() override;

 private:
  explicit VulkanDevice(std::unique_ptr<class VulkanGPU> gpu);
};

}  // namespace tgfx
