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

VulkanCommandQueue::VulkanCommandQueue(VulkanGPU* gpu) : gpu(gpu) {
}

VulkanCommandQueue::~VulkanCommandQueue() {
  cleanupPendingUploads();
  if (!pendingPresents.empty()) {
    vkDeviceWaitIdle(gpu->device());
    for (auto& present : pendingPresents) {
      if (present.imageAvailableSemaphore != VK_NULL_HANDLE) {
        vkDestroySemaphore(gpu->device(), present.imageAvailableSemaphore, nullptr);
      }
      // The image can no longer be presented; rebuild the swapchain as abandonPresents() does.
      if (present.outOfDate != nullptr) {
        *present.outOfDate = true;
      }
    }
  }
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
  if (!texture || !pixels) {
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

  auto originalLayout = vulkanTexture->currentLayout();
  pendingUploads.push_back({stagingBuffer, stagingAlloc, vulkanTexture, region, originalLayout});
  vulkanTexture->setCurrentLayout(VK_IMAGE_LAYOUT_GENERAL);
}

void VulkanCommandQueue::flushUploads(VkCommandBuffer commandBuffer,
                                      std::vector<VulkanGPU::PendingUpload>& uploads) {
  if (uploads.empty()) {
    return;
  }

  std::vector<VkImageMemoryBarrier> preCopyBarriers;
  std::unordered_set<VkImage> transitionedImages;
  VkPipelineStageFlags combinedSrcStage = 0;
  for (auto& upload : uploads) {
    // The dedup map keys on image only, assuming all uploads target mip level 0.
    DEBUG_ASSERT(upload.region.imageSubresource.mipLevel == 0);
    auto image = upload.texture->vulkanImage();
    if (transitionedImages.count(image)) {
      continue;
    }
    transitionedImages.insert(image);

    // Derive srcStage/srcAccess from the layout to ensure prior writes are visible to the copy.
    VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkAccessFlags srcAccess = 0;
    switch (upload.originalLayout) {
      case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
      case VK_IMAGE_LAYOUT_GENERAL:
        srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        srcAccess = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        break;
      case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        srcStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        srcAccess = VK_ACCESS_SHADER_READ_BIT;
        break;
      case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        srcAccess = VK_ACCESS_TRANSFER_WRITE_BIT;
        break;
      default:
        break;
    }
    combinedSrcStage |= srcStage;

    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = upload.originalLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    preCopyBarriers.push_back(barrier);
  }
  if (combinedSrcStage == 0) {
    combinedSrcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  }
  vkCmdPipelineBarrier(commandBuffer, combinedSrcStage, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                       nullptr, 0, nullptr, static_cast<uint32_t>(preCopyBarriers.size()),
                       preCopyBarriers.data());

  for (auto& upload : uploads) {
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
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    postCopyBarriers.push_back(barrier);
  }
  for (auto& upload : uploads) {
    upload.texture->setCurrentLayout(VK_IMAGE_LAYOUT_GENERAL);
  }
  vkCmdPipelineBarrier(
      commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
      nullptr, 0, nullptr, static_cast<uint32_t>(postCopyBarriers.size()), postCopyBarriers.data());
}

void VulkanCommandQueue::cleanupPendingUploads() {
  // These uploads never reached the GPU, so restore the layout each texture is still in.
  VulkanGPU::RollbackUploadLayouts(pendingUploads);
  for (auto& upload : pendingUploads) {
    vmaDestroyBuffer(gpu->allocator(), upload.stagingBuffer, upload.stagingAlloc);
  }
  pendingUploads.clear();
}

void VulkanCommandQueue::abandonPresents(std::vector<PendingPresent>& presents) {
  if (presents.empty()) {
    return;
  }
  // The acquired images can no longer be presented; rebuild the swapchains.
  vkDeviceWaitIdle(gpu->device());
  for (auto& present : presents) {
    if (present.imageAvailableSemaphore != VK_NULL_HANDLE) {
      vkDestroySemaphore(gpu->device(), present.imageAvailableSemaphore, nullptr);
    }
    if (present.outOfDate != nullptr) {
      *present.outOfDate = true;
    }
  }
  presents.clear();
}

CommandQueue::SubmitResult VulkanCommandQueue::submit(
    std::shared_ptr<CommandBuffer> commandBuffer) {
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkCommandPool renderPool = VK_NULL_HANDLE;
  FrameSession session = {};
  if (commandBuffer) {
    auto vulkanCmdBuffer = std::static_pointer_cast<VulkanCommandBuffer>(commandBuffer);
    cmd = vulkanCmdBuffer->vulkanCommandBuffer();
    // Capture the command pool before moving the session, since vulkanCommandPool() reads from it.
    renderPool = vulkanCmdBuffer->vulkanCommandPool();
    session = std::move(vulkanCmdBuffer->frameSession());
  }

  // Move all pending state to local scope so that any early return leaves the queue clean.
  auto uploads = std::move(pendingUploads);
  auto signalSem = std::move(pendingSignalSemaphore);
  auto waitSem = std::move(pendingWaitSemaphore);
  auto presents = std::move(pendingPresents);
  pendingUploads.clear();
  pendingSignalSemaphore = nullptr;
  pendingWaitSemaphore = nullptr;
  pendingPresents.clear();

  if (cmd == VK_NULL_HANDLE) {
    // Encoding failed: drop the acquired frames and rebuild their swapchains. Keep pending uploads
    // and the wait semaphore for the next successful submission, because texture data is
    // independent of this batch and later commands still depend on the earlier submission.
    gpu->reclaimAbandonedSession(std::move(session));
    pendingUploads = std::move(uploads);
    pendingWaitSemaphore = std::move(waitSem);
    abandonPresents(presents);
    return SubmitResult::Failed;
  }

  VkCommandBuffer uploadCmd = VK_NULL_HANDLE;
  if (!uploads.empty() && renderPool != VK_NULL_HANDLE) {
    VkCommandBufferAllocateInfo cmdAllocInfo = {};
    cmdAllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdAllocInfo.commandPool = renderPool;
    cmdAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdAllocInfo.commandBufferCount = 1;
    auto result = vkAllocateCommandBuffers(gpu->device(), &cmdAllocInfo, &uploadCmd);
    if (result == VK_SUCCESS) {
      VkCommandBufferBeginInfo beginInfo = {};
      beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
      beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      vkBeginCommandBuffer(uploadCmd, &beginInfo);
      flushUploads(uploadCmd, uploads);
      vkEndCommandBuffer(uploadCmd);
    } else {
      LOGE("VulkanCommandQueue::submit: failed to allocate upload command buffer (result=%d).",
           static_cast<int>(result));
      gpu->reclaimAbandonedSession(std::move(session));
      pendingUploads = std::move(uploads);
      pendingWaitSemaphore = std::move(waitSem);
      abandonPresents(presents);
      return SubmitResult::Failed;
    }
  }

  std::vector<VkCommandBuffer> cmdBuffers;
  if (uploadCmd != VK_NULL_HANDLE) {
    cmdBuffers.push_back(uploadCmd);
  }
  cmdBuffers.push_back(cmd);

  std::vector<VkImageMemoryBarrier> presentBarriers;
  for (auto& present : presents) {
    if (!present.presents) {
      continue;
    }
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = *present.layout;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = present.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = 0;
    presentBarriers.push_back(barrier);
  }
  if (!presentBarriers.empty() && renderPool != VK_NULL_HANDLE) {
    VkCommandBufferAllocateInfo presentAllocInfo = {};
    presentAllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    presentAllocInfo.commandPool = renderPool;
    presentAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    presentAllocInfo.commandBufferCount = 1;
    VkCommandBuffer presentCmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(gpu->device(), &presentAllocInfo, &presentCmd) != VK_SUCCESS) {
      LOGE("VulkanCommandQueue::submit: failed to allocate present command buffer.");
      gpu->reclaimAbandonedSession(std::move(session));
      pendingUploads = std::move(uploads);
      pendingWaitSemaphore = std::move(waitSem);
      abandonPresents(presents);
      return SubmitResult::Failed;
    }
    VkCommandBufferBeginInfo presentBeginInfo = {};
    presentBeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    presentBeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(presentCmd, &presentBeginInfo);
    vkCmdPipelineBarrier(presentCmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                         static_cast<uint32_t>(presentBarriers.size()), presentBarriers.data());
    vkEndCommandBuffer(presentCmd);
    cmdBuffers.push_back(presentCmd);
  }

  VulkanGPU::SubmitRequest request = {};
  request.session = std::move(session);
  request.uploads = std::move(uploads);
  request.commandBuffers = std::move(cmdBuffers);
  request.signalSemaphore = std::move(signalSem);
  // Keep the wait semaphore here as well: a failed submission must wait for the same earlier work
  // before the next batch, otherwise a later batch may read the unfinished result.
  request.waitSemaphore = waitSem;
  request.frameTime = _frameTime;
  for (auto& present : presents) {
    request.presents.push_back(VulkanGPU::SubmitRequest::PresentInfo{
        present.swapchain, present.imageIndex, present.imageAvailableSemaphore,
        present.presentSemaphore, present.layout, present.outOfDate, present.presents});
  }

  if (!gpu->executeSubmission(std::move(request))) {
    pendingWaitSemaphore = std::move(waitSem);
    return SubmitResult::Failed;
  }
  return SubmitResult::Submitted;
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
  pendingWaitSemaphore = std::static_pointer_cast<VulkanSemaphore>(semaphore);
}

void VulkanCommandQueue::scheduleAcquireWait(VkSemaphore imageAvailableSemaphore,
                                             std::shared_ptr<bool> outOfDate) {
  PendingPresent entry = {};
  entry.imageAvailableSemaphore = imageAvailableSemaphore;
  entry.outOfDate = std::move(outOfDate);
  entry.presents = false;
  pendingPresents.push_back(std::move(entry));
}

void VulkanCommandQueue::schedulePresent(VkSwapchainKHR swapchain, uint32_t imageIndex,
                                         VkImage image, VkSemaphore presentSemaphore,
                                         std::shared_ptr<VkImageLayout> layout,
                                         std::shared_ptr<bool> outOfDate) {
  PendingPresent entry = {};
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
  // Release acquired frames that were never submitted.
  abandonPresents(pendingPresents);
  if (!pendingUploads.empty()) {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = gpu->graphicsQueueIndex();
    if (vkCreateCommandPool(gpu->device(), &poolInfo, nullptr, &pool) != VK_SUCCESS) {
      LOGE("VulkanCommandQueue::waitUntilCompleted: failed to create command pool for flush.");
      cleanupPendingUploads();
      gpu->waitAllInflightSubmissions();
      return;
    }
    VkCommandBufferAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = pool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(gpu->device(), &allocInfo, &cmd) != VK_SUCCESS) {
      LOGE("VulkanCommandQueue::waitUntilCompleted: failed to allocate command buffer for flush.");
      vkDestroyCommandPool(gpu->device(), pool, nullptr);
      cleanupPendingUploads();
      gpu->waitAllInflightSubmissions();
      return;
    }
    VkCommandBufferBeginInfo beginInfo = {};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &beginInfo);
    flushUploads(cmd, pendingUploads);
    vkEndCommandBuffer(cmd);

    VulkanGPU::SubmitRequest request = {};
    request.session.commandPool = pool;
    request.commandBuffers = {cmd};
    request.uploads = std::move(pendingUploads);
    request.frameTime = _frameTime;
    pendingUploads.clear();
    gpu->executeSubmission(std::move(request));
  }
  gpu->waitAllInflightSubmissions();
}

}  // namespace tgfx
