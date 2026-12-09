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

#include "VulkanCommandQueue.h"
#include <unordered_set>
#include "VulkanBuffer.h"
#include "VulkanCommandBuffer.h"
#include "VulkanSemaphore.h"
#include "VulkanTexture.h"
#include "VulkanUtil.h"
#include "core/utils/Log.h"
#include "vk_mem_alloc.h"

namespace tgfx {
namespace {
constexpr uint64_t COMPLETION_WAIT_TIMEOUT_NS = 100000000;

struct WaitForVulkanCompletion {
  bool operator()(RecordingCompletionResult& result) const {
    auto native = semaphore->vulkanSemaphore();
    auto value = semaphore->signalValue();
    VkSemaphoreWaitInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO_KHR;
    info.semaphoreCount = 1;
    info.pSemaphores = &native;
    info.pValues = &value;
    while (!watcher->isStopping()) {
      auto status = wait(device, &info, COMPLETION_WAIT_TIMEOUT_NS);
      if (status == VK_TIMEOUT) {
        continue;
      }
      if (status == VK_SUCCESS) {
        result.status = RecordingCompletionStatus::Completed;
      } else {
        result.errorDomain = "Vulkan";
        result.errorCode = status;
        result.errorMessage = status == VK_ERROR_DEVICE_LOST ? "Vulkan device lost."
                                                             : "Vulkan completion wait failed.";
      }
      return true;
    }
    return false;
  }

  VkDevice device = VK_NULL_HANDLE;
  PFN_vkWaitSemaphoresKHR wait = nullptr;
  const CompletionWatcher* watcher = nullptr;
  std::shared_ptr<VulkanSemaphore> semaphore = nullptr;
};
}  // namespace

VulkanCommandQueue::VulkanCommandQueue(VulkanGPU* gpu) : gpu(gpu) {
  if (gpu->extensions().timelineSemaphore) {
    // TGFX creates Vulkan 1.1 instances. The 1.2 core entry point is not guaranteed to exist.
    waitForTimelineSemaphores = reinterpret_cast<PFN_vkWaitSemaphoresKHR>(
        vkGetDeviceProcAddr(gpu->device(), "vkWaitSemaphoresKHR"));
  }
}

VulkanCommandQueue::~VulkanCommandQueue() {
  completionWatcher.stopAndJoin();
  cleanupPendingUploads();
  gpu->abandonPresents(pendingPresents);
}

std::chrono::steady_clock::time_point VulkanCommandQueue::completedFrameTime() const {
  return gpu->lastFenceSignalTime();
}

void VulkanCommandQueue::writeBuffer(std::shared_ptr<GPUBuffer> buffer, size_t bufferOffset,
                                     const void* data, size_t size) {
  if (!buffer || !data || size == 0) {
    return;
  }
  auto vulkanBuffer = std::static_pointer_cast<VulkanBuffer>(buffer);
  auto mapped = vulkanBuffer->map(bufferOffset, size);
  if (mapped) {
    memcpy(mapped, data, size);
    vulkanBuffer->unmap();
  }
}

void VulkanCommandQueue::writeTexture(std::shared_ptr<Texture> texture, const Rect& rect,
                                      const void* pixels, size_t rowBytes) {
  if (!texture || !pixels || gpu->isContextLost()) {
    return;
  }
  auto vulkanTexture = std::static_pointer_cast<VulkanTexture>(texture);

  auto width = static_cast<uint32_t>(rect.width());
  auto height = static_cast<uint32_t>(rect.height());
  auto bytesPerPixel = static_cast<uint32_t>(VkFormatBytesPerPixel(vulkanTexture->vulkanFormat()));
  size_t tightRowBytes = width * bytesPerPixel;
  size_t stagingSize = tightRowBytes * height;

  VkBufferCreateInfo bufferInfo = {};
  bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bufferInfo.size = stagingSize;
  bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

  VmaAllocationCreateInfo allocInfo = {};
  allocInfo.flags =
      VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
  allocInfo.usage = VMA_MEMORY_USAGE_AUTO;

  VkBuffer stagingBuffer = VK_NULL_HANDLE;
  VmaAllocation stagingAlloc = VK_NULL_HANDLE;
  VmaAllocationInfo stagingAllocInfo = {};
  auto result = vmaCreateBuffer(gpu->allocator(), &bufferInfo, &allocInfo, &stagingBuffer,
                                &stagingAlloc, &stagingAllocInfo);
  if (result != VK_SUCCESS) {
    LOGE("VulkanCommandQueue::writeTexture: staging buffer creation failed.");
    return;
  }

  auto srcRowBytes = rowBytes > 0 ? rowBytes : tightRowBytes;
  auto dst = static_cast<uint8_t*>(stagingAllocInfo.pMappedData);
  auto src = static_cast<const uint8_t*>(pixels);
  for (uint32_t row = 0; row < height; row++) {
    memcpy(dst + row * tightRowBytes, src + row * srcRowBytes, tightRowBytes);
  }
  // Flush is required for non-coherent memory; VMA turns it into a no-op for coherent memory.
  vmaFlushAllocation(gpu->allocator(), stagingAlloc, 0, stagingSize);

  VkBufferImageCopy region = {};
  region.bufferOffset = 0;
  region.bufferRowLength = 0;
  region.bufferImageHeight = 0;
  // Currently only mip level 0 is supported. flushUploads() deduplicates barriers by image handle
  // alone and uses VK_REMAINING_MIP_LEVELS, which is correct only when all uploads target mip 0.
  // If a mipLevel parameter is added to writeTexture, both the dedup key and the barrier range must
  // be updated to track per-mip state.
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageOffset = {static_cast<int32_t>(rect.x()), static_cast<int32_t>(rect.y()), 0};
  region.imageExtent = {width, height, 1};

  pendingUploadImages.insert(vulkanTexture->vulkanImage());
  pendingUploads.push_back({stagingBuffer, stagingAlloc, std::move(vulkanTexture), region});
}

VkImageLayout VulkanCommandQueue::layoutAfterUploads(const VulkanTexture& texture) const {
  return pendingUploadImages.count(texture.vulkanImage()) != 0 ? VK_IMAGE_LAYOUT_GENERAL
                                                               : texture.currentLayout();
}

void VulkanCommandQueue::flushUploads(VkCommandBuffer commandBuffer) {
  std::vector<VkImageMemoryBarrier> preCopyBarriers;
  std::unordered_set<VkImage> transitionedImages;
  VkPipelineStageFlags combinedSrcStage = 0;
  for (auto& upload : pendingUploads) {
    DEBUG_ASSERT(upload.region.imageSubresource.mipLevel == 0);
    auto image = upload.texture->vulkanImage();
    if (!transitionedImages.insert(image).second) {
      continue;
    }
    auto oldLayout = upload.texture->currentLayout();
    bool hasContents = oldLayout != VK_IMAGE_LAYOUT_UNDEFINED;
    combinedSrcStage |=
        hasContents ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;

    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    barrier.srcAccessMask =
        hasContents ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT : 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    preCopyBarriers.push_back(barrier);
  }
  if (combinedSrcStage == 0) {
    combinedSrcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  }
  vkCmdPipelineBarrier(commandBuffer, combinedSrcStage, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                       nullptr, 0, nullptr, static_cast<uint32_t>(preCopyBarriers.size()),
                       preCopyBarriers.data());

  for (auto& upload : pendingUploads) {
    vkCmdCopyBufferToImage(commandBuffer, upload.stagingBuffer, upload.texture->vulkanImage(),
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &upload.region);
  }

  std::vector<VkImageMemoryBarrier> postCopyBarriers;
  postCopyBarriers.reserve(transitionedImages.size());
  for (auto image : transitionedImages) {
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    postCopyBarriers.push_back(barrier);
  }
  vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                       static_cast<uint32_t>(postCopyBarriers.size()), postCopyBarriers.data());
}

void VulkanCommandQueue::cleanupPendingUploads() {
  for (auto& upload : pendingUploads) {
    vmaDestroyBuffer(gpu->allocator(), upload.stagingBuffer, upload.stagingAlloc);
  }
  pendingUploads.clear();
  pendingUploadImages.clear();
}

VkCommandBuffer VulkanCommandQueue::beginCommands(VkCommandPool pool) {
  VkCommandBufferAllocateInfo allocInfo = {};
  allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  allocInfo.commandPool = pool;
  allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocInfo.commandBufferCount = 1;
  VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
  auto result = vkAllocateCommandBuffers(gpu->device(), &allocInfo, &commandBuffer);
  if (result != VK_SUCCESS) {
    LOGE("VulkanCommandQueue: vkAllocateCommandBuffers failed: %s", VkResultToString(result));
    return VK_NULL_HANDLE;
  }
  VkCommandBufferBeginInfo beginInfo = {};
  beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  result = vkBeginCommandBuffer(commandBuffer, &beginInfo);
  if (result != VK_SUCCESS) {
    LOGE("VulkanCommandQueue: vkBeginCommandBuffer failed: %s", VkResultToString(result));
    return VK_NULL_HANDLE;
  }
  return commandBuffer;
}

static bool EndCommands(VkCommandBuffer commandBuffer) {
  auto result = vkEndCommandBuffer(commandBuffer);
  if (result != VK_SUCCESS) {
    LOGE("VulkanCommandQueue: vkEndCommandBuffer failed: %s", VkResultToString(result));
    return false;
  }
  return true;
}

VkCommandBuffer VulkanCommandQueue::recordUploads(VkCommandPool pool) {
  auto commandBuffer = beginCommands(pool);
  if (commandBuffer == VK_NULL_HANDLE) {
    return VK_NULL_HANDLE;
  }
  flushUploads(commandBuffer);
  return EndCommands(commandBuffer) ? commandBuffer : VK_NULL_HANDLE;
}

CommandQueue::SubmitResult VulkanCommandQueue::discardSubmission(FrameSession session) {
  pendingSignalSemaphore = nullptr;
  gpu->abandonPresents(pendingPresents);
  gpu->reclaimAbandonedSession(std::move(session));
  return SubmitResult::Failed;
}

CommandQueue::SubmitResult VulkanCommandQueue::submit(
    std::shared_ptr<CommandBuffer> commandBuffer) {
  return submitWithCompletion(std::move(commandBuffer), {});
}

CommandQueue::SubmitResult VulkanCommandQueue::submitWithCompletion(
    std::shared_ptr<CommandBuffer> commandBuffer, RecordingCompletion completion) {
  if (commandBuffer == nullptr) {
    return discardSubmission({});
  }
  auto vulkanCommandBuffer = std::static_pointer_cast<VulkanCommandBuffer>(commandBuffer);
  VulkanGPU::SubmitRequest request = {};
  request.session = std::move(vulkanCommandBuffer->frameSession());
  auto pool = request.session.commandPool;
  if (request.session.commandBuffer == VK_NULL_HANDLE || pool == VK_NULL_HANDLE) {
    return discardSubmission(std::move(request.session));
  }
  if (completion) {
    if (!supportsRecordingCompletion()) {
      return discardSubmission(std::move(request.session));
    }
    request.completionSemaphore = VulkanSemaphore::Make(gpu);
    if (request.completionSemaphore == nullptr) {
      LOGE("VulkanCommandQueue::submitWithCompletion: failed to create a completion semaphore.");
      return discardSubmission(std::move(request.session));
    }
  }

  for (const auto& layout : request.session.imageLayouts) {
    auto submittedLayout =
        pendingUploadImages.count(layout.image) != 0 ? VK_IMAGE_LAYOUT_GENERAL : *layout.state;
    if (layout.initialLayout && *layout.initialLayout != submittedLayout) {
      LOGE("VulkanCommandQueue::submit: image layout changed after recording.");
      return discardSubmission(std::move(request.session));
    }
  }
  if (!pendingUploads.empty()) {
    auto uploadCmd = recordUploads(pool);
    if (uploadCmd == VK_NULL_HANDLE) {
      return discardSubmission(std::move(request.session));
    }
    request.commandBuffers.push_back(uploadCmd);
  }
  request.commandBuffers.push_back(request.session.commandBuffer);

  std::vector<VkImageMemoryBarrier> presentBarriers;
  for (const auto& present : pendingPresents) {
    if (!present.presents) {
      continue;
    }
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout =
        pendingUploadImages.count(present.image) != 0 ? VK_IMAGE_LAYOUT_GENERAL : *present.layout;
    for (const auto& layout : request.session.imageLayouts) {
      if (layout.state == present.layout) {
        barrier.oldLayout = layout.finalLayout;
        break;
      }
    }
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = present.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    presentBarriers.push_back(barrier);
  }
  if (!presentBarriers.empty()) {
    auto presentCmd = beginCommands(pool);
    if (presentCmd == VK_NULL_HANDLE) {
      return discardSubmission(std::move(request.session));
    }
    vkCmdPipelineBarrier(presentCmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                         static_cast<uint32_t>(presentBarriers.size()), presentBarriers.data());
    if (!EndCommands(presentCmd)) {
      return discardSubmission(std::move(request.session));
    }
    request.commandBuffers.push_back(presentCmd);
  }

  auto semaphore = request.completionSemaphore;
  request.signalSemaphore = std::move(pendingSignalSemaphore);
  request.presents.swap(pendingPresents);
  auto result = submitRequest(std::move(request));
  if (!completion || result == SubmitResult::Failed) {
    return result;
  }
  if (result == SubmitResult::SubmittedWithoutOutputs) {
    RecordingCompletionResult error = {};
    error.errorDomain = "Vulkan";
    error.errorMessage = "Vulkan submission outputs are unavailable.";
    completion(std::move(error));
    return result;
  }
  completionWatcher.enqueue(WaitForVulkanCompletion{gpu->device(), waitForTimelineSemaphores,
                                                    &completionWatcher, std::move(semaphore)},
                            std::move(completion));
  return result;
}

CommandQueue::SubmitResult VulkanCommandQueue::submitRequest(VulkanGPU::SubmitRequest request) {
  request.uploads.swap(pendingUploads);
  request.waitSemaphores.swap(pendingWaitSemaphores);
  request.frameTime = _frameTime;
  if (!gpu->executeSubmission(request)) {
    pendingWaitSemaphores.swap(request.waitSemaphores);
    pendingUploads.swap(request.uploads);
    gpu->abandonPresents(request.presents);
    gpu->reclaimAbandonedSession(std::move(request.session));
    if (gpu->isContextLost()) {
      pendingWaitSemaphores.clear();
      cleanupPendingUploads();
    }
    return SubmitResult::Failed;
  }
  pendingUploadImages.clear();
  return gpu->isContextLost() ? SubmitResult::SubmittedWithoutOutputs : SubmitResult::Submitted;
}

std::shared_ptr<Semaphore> VulkanCommandQueue::insertSemaphore() {
  auto semaphore = VulkanSemaphore::Make(gpu);
  if (semaphore == nullptr) {
    return nullptr;
  }
  pendingSignalSemaphore = semaphore;
  return semaphore;
}

void VulkanCommandQueue::waitSemaphore(std::shared_ptr<Semaphore> semaphore) {
  if (semaphore == nullptr) {
    return;
  }
  auto wait = std::static_pointer_cast<VulkanSemaphore>(std::move(semaphore));
  for (auto& pending : pendingWaitSemaphores) {
    if (pending->vulkanSemaphore() == wait->vulkanSemaphore()) {
      if (wait->signalValue() > pending->signalValue()) {
        pending = std::move(wait);
      }
      return;
    }
  }
  pendingWaitSemaphores.push_back(std::move(wait));
}

void VulkanCommandQueue::scheduleAcquireWait(VulkanAcquireSync acquire,
                                             std::shared_ptr<bool> outOfDate) {
  VulkanGPU::SubmitRequest::PresentInfo entry = {};
  entry.acquire = acquire;
  entry.outOfDate = std::move(outOfDate);
  pendingPresents.push_back(std::move(entry));
}

void VulkanCommandQueue::schedulePresent(VkSwapchainKHR swapchain, uint32_t imageIndex,
                                         VkImage image, VkSemaphore presentSemaphore,
                                         std::shared_ptr<VkImageLayout> layout,
                                         std::shared_ptr<bool> outOfDate) {
  VulkanGPU::SubmitRequest::PresentInfo entry = {};
  entry.swapchain = swapchain;
  entry.imageIndex = imageIndex;
  entry.image = image;
  entry.presentSemaphore = presentSemaphore;
  entry.layout = std::move(layout);
  entry.outOfDate = std::move(outOfDate);
  entry.presents = true;
  pendingPresents.push_back(std::move(entry));
}

void VulkanCommandQueue::waitUntilCompleted() {
  if (gpu == nullptr) {
    return;
  }
  gpu->abandonPresents(pendingPresents);
  if (!pendingUploads.empty() && !gpu->isContextLost()) {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = gpu->graphicsQueueIndex();
    auto result = vkCreateCommandPool(gpu->device(), &poolInfo, nullptr, &pool);
    if (result != VK_SUCCESS) {
      LOGE("VulkanCommandQueue::waitUntilCompleted: vkCreateCommandPool failed: %s",
           VkResultToString(result));
      cleanupPendingUploads();
    } else {
      auto cmd = recordUploads(pool);
      if (cmd == VK_NULL_HANDLE) {
        vkDestroyCommandPool(gpu->device(), pool, nullptr);
        cleanupPendingUploads();
      } else {
        VulkanGPU::SubmitRequest request = {};
        request.session.commandPool = pool;
        request.commandBuffers = {cmd};
        if (submitRequest(std::move(request)) == SubmitResult::Failed) {
          cleanupPendingUploads();
        }
      }
    }
  }
  gpu->waitAllInflightSubmissions();
  gpu->reclaimRetiredSwapchains();
}

}  // namespace tgfx
