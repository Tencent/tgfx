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
#include <unordered_set>
#include <vector>
#include "VulkanPresentationState.h"
#include "gpu/CompletionWatcher.h"
#include "gpu/vulkan/VulkanGPU.h"
#include "tgfx/gpu/CommandQueue.h"

namespace tgfx {

class VulkanSemaphore;
class VulkanTexture;

/**
 * Thin coordination layer satisfying the public CommandQueue interface. Does NOT own any GPU
 * synchronization primitives (fences, inflight tracking) — those belong to VulkanGPU.
 *
 * Holds only the data accumulated between two consecutive submit() calls:
 *   - pendingUploads: staging buffers from writeTexture(), consumed by submit().
 *   - pendingPresents: one swapchain frame per window from schedulePresent(), consumed by
 *     submit() and aggregated into a single vkQueueSubmit + vkQueuePresentKHR batch.
 *   - pendingSignalSemaphores/pendingWaitSemaphores: from insertSemaphore()/waitSemaphore(),
 *     consumed by submit(). All pending signal semaphores are encoded into the next submission.
 *
 * On submit(), this class assembles the upload/render/present command buffers and the SubmitRequest
 * struct, then delegates everything to VulkanGPU::executeSubmission() which handles fence
 * allocation, backpressure, vkQueueSubmit, inflight tracking, and vkQueuePresentKHR.
 *
 * writeTexture() uses deferred semantics: pixel data is immediately copied into a staging buffer
 * (CPU-only operation), but the GPU-side copy command is recorded at the next submit() time. This
 * allows multiple uploads to be batched into one command buffer alongside render commands.
 */
class VulkanCommandQueue : public CommandQueue {
 public:
  explicit VulkanCommandQueue(VulkanGPU* gpu);

  ~VulkanCommandQueue() override;

  std::chrono::steady_clock::time_point completedFrameTime() const override;

  void writeBuffer(std::shared_ptr<GPUBuffer> buffer, size_t bufferOffset, const void* data,
                   size_t size) override;

  void writeTexture(std::shared_ptr<Texture> texture, const Rect& rect, const void* pixels,
                    size_t rowBytes) override;

  SubmitResult submit(std::shared_ptr<CommandBuffer> commandBuffer) override;

  std::shared_ptr<Semaphore> insertSemaphore() override;

  void waitSemaphore(std::shared_ptr<Semaphore> semaphore) override;

  void waitUntilCompleted() override;

  /// Returns the image layout that commands submitted after the pending uploads will see.
  VkImageLayout layoutAfterUploads(const VulkanTexture& texture) const;

  /// Transfers the acquire synchronization objects to the next submission.
  void scheduleAcquireWait(VulkanAcquireSync acquire, std::shared_ptr<bool> outOfDate);

  /// Presents an acquired swapchain image at the end of the next submit().
  void schedulePresent(VkSwapchainKHR swapchain, uint32_t imageIndex, VkImage image,
                       VkSemaphore presentSemaphore, std::shared_ptr<VkImageLayout> layout,
                       std::shared_ptr<bool> outOfDate);

 private:
  bool supportsRecordingCompletion() const override {
    return waitForTimelineSemaphores != nullptr;
  }

  SubmitResult submitWithCompletion(std::shared_ptr<CommandBuffer> commandBuffer,
                                    RecordingCompletion completion) override;

  VkCommandBuffer beginCommands(VkCommandPool pool);
  VkCommandBuffer recordUploads(VkCommandPool pool);
  void flushUploads(VkCommandBuffer commandBuffer);
  void cleanupPendingUploads();
  SubmitResult discardSubmission(FrameSession session);
  SubmitResult submitRequest(VulkanGPU::SubmitRequest request);

  VulkanGPU* gpu = nullptr;

  // Produced by writeTexture(), consumed by submit() which records copy commands into the
  // command buffer and then moves staging buffers into InflightSubmission for deferred cleanup.
  std::vector<VulkanGPU::PendingUpload> pendingUploads;
  std::unordered_set<VkImage> pendingUploadImages;

  // Produced by insertSemaphore()/waitSemaphore(), consumed by submit().
  std::vector<std::shared_ptr<VulkanSemaphore>> pendingSignalSemaphores;
  std::vector<std::shared_ptr<VulkanSemaphore>> pendingWaitSemaphores;

  // Produced by scheduleAcquireWait() and schedulePresent(), consumed by submit().
  std::vector<VulkanGPU::SubmitRequest::PresentInfo> pendingPresents;

  // Waits on a dedicated timeline semaphore signalled by the target submission. The semaphore is
  // CPU-waitable, so delivery does not depend on the context thread polling.
  PFN_vkWaitSemaphoresKHR waitForTimelineSemaphores = nullptr;
  CompletionWatcher completionWatcher;
};

}  // namespace tgfx
