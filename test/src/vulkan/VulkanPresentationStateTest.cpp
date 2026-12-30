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

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <utility>
#include "gpu/vulkan/VulkanCommandQueue.h"
#include "gpu/vulkan/VulkanGPU.h"
#include "gpu/vulkan/VulkanPresentationState.h"
#include "gpu/vulkan/VulkanSemaphore.h"
#include "gpu/vulkan/VulkanTexture.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/vulkan/VulkanDevice.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(VulkanPresentationStateTest, SubmissionAggregation) {
  VulkanSubmissionPlan plan;
  // A frame first used and presented by the same submission.
  plan.add(true, false);
  plan.add(false, true);
  // A frame only used by this submission (for example a readback): waits, never presents.
  plan.add(true, false);
  // A frame whose acquire wait was wired by an earlier submission: presents without waiting.
  plan.add(false, true);
  EXPECT_EQ(plan.acquireWaitCount, 2u);
  EXPECT_EQ(plan.signalCount, 2u);
}

TGFX_TEST(VulkanPresentationStateTest, LayoutAndReadbackSupport) {
  VulkanSwapchainImageState state;
  EXPECT_EQ(*state.layout, VK_IMAGE_LAYOUT_UNDEFINED);

  EXPECT_TRUE(VulkanSupportsReadback(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
  EXPECT_FALSE(VulkanSupportsReadback(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
}

static std::shared_ptr<CommandBuffer> RecordPass(VulkanGPU* gpu,
                                                 const std::shared_ptr<Texture>& texture,
                                                 LoadAction loadAction) {
  auto encoder = gpu->createCommandEncoder();
  if (encoder == nullptr) {
    return nullptr;
  }
  auto pass = encoder->beginRenderPass(RenderPassDescriptor(texture, loadAction));
  if (pass == nullptr) {
    return nullptr;
  }
  pass->end();
  return encoder->finish();
}

TGFX_TEST(VulkanPresentationStateTest, AbandonedCommandsDoNotChangeSubmittedLayout) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Vulkan backend not available";
  }
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  TextureDescriptor descriptor(16, 16, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto texture = std::static_pointer_cast<VulkanTexture>(gpu->createTexture(descriptor));
  ASSERT_TRUE(texture != nullptr);
  ASSERT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_UNDEFINED);

  auto abandoned = RecordPass(gpu, texture, LoadAction::Clear);
  ASSERT_TRUE(abandoned != nullptr);
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_UNDEFINED);
  auto submitted = RecordPass(gpu, texture, LoadAction::Clear);
  ASSERT_TRUE(submitted != nullptr);
  EXPECT_EQ(gpu->queue()->submit(std::move(submitted)), CommandQueue::SubmitResult::Submitted);
  abandoned.reset();
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_GENERAL);
  gpu->queue()->waitUntilCompleted();
}

static void CheckPreRecordedPassAfterClear(LoadAction action, CommandQueue::SubmitResult expected) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Vulkan backend not available";
  }
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  TextureDescriptor descriptor(16, 16, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto texture = std::static_pointer_cast<VulkanTexture>(gpu->createTexture(descriptor));
  ASSERT_TRUE(texture != nullptr);
  ASSERT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_UNDEFINED);

  auto first = RecordPass(gpu, texture, LoadAction::Clear);
  auto second = RecordPass(gpu, texture, action);
  ASSERT_TRUE(first && second);
  auto queue = gpu->queue();
  ASSERT_EQ(queue->submit(std::move(first)), CommandQueue::SubmitResult::Submitted);
  ASSERT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_GENERAL);
  EXPECT_EQ(queue->submit(std::move(second)), expected);
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_GENERAL);
  if (action == LoadAction::Load) {
    // Re-recording against the submitted layout must allow the load.
    auto retry = RecordPass(gpu, texture, LoadAction::Load);
    ASSERT_NE(retry, nullptr);
    EXPECT_EQ(queue->submit(std::move(retry)), CommandQueue::SubmitResult::Submitted);
  }
  queue->waitUntilCompleted();
}

TGFX_TEST(VulkanPresentationStateTest, PreRecordedClearsCanSubmitInSequence) {
  CheckPreRecordedPassAfterClear(LoadAction::Clear, CommandQueue::SubmitResult::Submitted);
}

TGFX_TEST(VulkanPresentationStateTest, PreRecordedDiscardCanFollowClear) {
  CheckPreRecordedPassAfterClear(LoadAction::DontCare, CommandQueue::SubmitResult::Submitted);
}

TGFX_TEST(VulkanPresentationStateTest, PreRecordedLoadRejectsChangedLayout) {
  // Load was recorded against an uninitialized image. It cannot preserve the intervening clear.
  CheckPreRecordedPassAfterClear(LoadAction::Load, CommandQueue::SubmitResult::Failed);
}

static VKAPI_ATTR VkResult VKAPI_CALL RejectFramebuffer(VkDevice, const VkFramebufferCreateInfo*,
                                                        const VkAllocationCallbacks*,
                                                        VkFramebuffer*) {
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

TGFX_TEST(VulkanPresentationStateTest, FramebufferFailureDoesNotRecordLayoutChange) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  TextureDescriptor descriptor(16, 16, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT);
  auto texture = std::static_pointer_cast<VulkanTexture>(gpu->createTexture(descriptor));
  ASSERT_TRUE(texture != nullptr);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);

  auto createFramebuffer = vkCreateFramebuffer;
  vkCreateFramebuffer = RejectFramebuffer;
  auto pass = encoder->beginRenderPass(RenderPassDescriptor(texture, LoadAction::Clear));
  vkCreateFramebuffer = createFramebuffer;
  ASSERT_TRUE(pass == nullptr);
  auto commands = encoder->finish();
  ASSERT_TRUE(commands != nullptr);
  EXPECT_EQ(gpu->queue()->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_UNDEFINED);
  gpu->queue()->waitUntilCompleted();
}

static VKAPI_ATTR VkResult VKAPI_CALL RejectSubmit(VkQueue, uint32_t, const VkSubmitInfo*,
                                                   VkFence) {
  return VK_ERROR_OUT_OF_HOST_MEMORY;
}

static PFN_vkQueueSubmit QueueSubmitForUploadTest = nullptr;
static std::array<VkSemaphore, 2> ExpectedUploadWaits = {};
static std::array<bool, 2> UploadWaitsWereSubmitted = {};

static VKAPI_ATTR VkResult VKAPI_CALL InspectUploadWait(VkQueue queue, uint32_t count,
                                                        const VkSubmitInfo* submits,
                                                        VkFence fence) {
  for (uint32_t i = 0; i < count; i++) {
    const auto& submit = submits[i];
    for (uint32_t j = 0; j < submit.waitSemaphoreCount; j++) {
      for (size_t index = 0; index < ExpectedUploadWaits.size(); ++index) {
        if (submit.pWaitSemaphores[j] == ExpectedUploadWaits[index] &&
            (submit.pWaitDstStageMask[j] & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT) != 0) {
          UploadWaitsWereSubmitted[index] = true;
        }
      }
    }
  }
  return QueueSubmitForUploadTest(queue, count, submits, fence);
}

static int SubmitCountForInspection = 0;

static VKAPI_ATTR VkResult VKAPI_CALL CountSubmits(VkQueue queue, uint32_t count,
                                                   const VkSubmitInfo* submits, VkFence fence) {
  SubmitCountForInspection += static_cast<int>(count);
  return QueueSubmitForUploadTest(queue, count, submits, fence);
}

TGFX_TEST(VulkanPresentationStateTest, EmptyQueueWaitSubmitsNothing) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  auto queue = gpu->queue();
  auto wait = VulkanSemaphore::Make(gpu);
  if (wait == nullptr) {
    GTEST_SKIP() << "Timeline semaphores not available";
  }
  queue->waitSemaphore(wait);

  QueueSubmitForUploadTest = vkQueueSubmit;
  SubmitCountForInspection = 0;
  vkQueueSubmit = CountSubmits;
  queue->waitUntilCompleted();
  vkQueueSubmit = QueueSubmitForUploadTest;
  QueueSubmitForUploadTest = nullptr;
  // The placeholder upload is already submitted at device creation, so an empty queue has nothing
  // to flush: an internal submission here would carry the caller's pending wait semaphore.
  EXPECT_EQ(SubmitCountForInspection, 0);
}

TGFX_TEST(VulkanPresentationStateTest, UploadsPreserveWaitAfterRejectedSubmission) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  auto queue = gpu->queue();
  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  auto commands = encoder->finish();
  ASSERT_TRUE(commands != nullptr);
  auto signal = std::static_pointer_cast<VulkanSemaphore>(queue->insertSemaphore());
  if (signal == nullptr) {
    GTEST_SKIP() << "Timeline semaphores not available";
  }
  ASSERT_EQ(queue->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  queue->waitSemaphore(signal);

  TextureDescriptor descriptor(1, 1, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto texture = std::static_pointer_cast<VulkanTexture>(gpu->createTexture(descriptor));
  ASSERT_TRUE(texture != nullptr);
  std::array<uint8_t, 4> pixels = {24, 48, 96, 255};
  queue->writeTexture(texture, Rect::MakeWH(1, 1), pixels.data(), pixels.size());
  commands = RecordPass(gpu, texture, LoadAction::Clear);
  ASSERT_TRUE(commands != nullptr);
  auto queueSubmit = vkQueueSubmit;
  vkQueueSubmit = RejectSubmit;
  auto result = queue->submit(std::move(commands));
  vkQueueSubmit = queueSubmit;
  EXPECT_EQ(result, CommandQueue::SubmitResult::Failed);
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_UNDEFINED);

  auto secondWait = VulkanSemaphore::Make(gpu);
  ASSERT_TRUE(secondWait != nullptr);
  queue->waitSemaphore(secondWait);
  QueueSubmitForUploadTest = queueSubmit;
  ExpectedUploadWaits = {signal->vulkanSemaphore(), secondWait->vulkanSemaphore()};
  UploadWaitsWereSubmitted = {};
  vkQueueSubmit = InspectUploadWait;
  queue->waitUntilCompleted();
  vkQueueSubmit = queueSubmit;
  QueueSubmitForUploadTest = nullptr;
  ExpectedUploadWaits = {};
  EXPECT_TRUE(UploadWaitsWereSubmitted[0]);
  EXPECT_TRUE(UploadWaitsWereSubmitted[1]);
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_GENERAL);

  auto buffer = gpu->createBuffer(pixels.size(), GPUBufferUsage::READBACK);
  ASSERT_TRUE(buffer != nullptr);
  encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  ASSERT_TRUE(encoder->copyTextureToBuffer(texture, Rect::MakeWH(1, 1), buffer));
  EXPECT_EQ(queue->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  queue->waitUntilCompleted();
  auto data = static_cast<const uint8_t*>(buffer->map());
  ASSERT_TRUE(data != nullptr);
  EXPECT_EQ((std::array<uint8_t, 4>{data[0], data[1], data[2], data[3]}), pixels);
  buffer->unmap();
}

// The flush waitUntilCompleted runs on its own has to keep the uploads when the submit is rejected:
// dropping them would leave a texture whose content was queued at creation, such as the
// placeholder, reading uninitialized memory for the rest of the device's life.
TGFX_TEST(VulkanPresentationStateTest, UploadsSurviveARejectedFlushInWaitUntilCompleted) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  auto queue = gpu->queue();
  TextureDescriptor descriptor(1, 1, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto texture = std::static_pointer_cast<VulkanTexture>(gpu->createTexture(descriptor));
  ASSERT_TRUE(texture != nullptr);
  std::array<uint8_t, 4> pixels = {24, 48, 96, 255};
  queue->writeTexture(texture, Rect::MakeWH(1, 1), pixels.data(), pixels.size());

  auto queueSubmit = vkQueueSubmit;
  vkQueueSubmit = RejectSubmit;
  queue->waitUntilCompleted();
  vkQueueSubmit = queueSubmit;
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_UNDEFINED);

  // The upload is still queued, so the next flush applies it.
  queue->waitUntilCompleted();
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_GENERAL);

  auto buffer = gpu->createBuffer(pixels.size(), GPUBufferUsage::READBACK);
  ASSERT_TRUE(buffer != nullptr);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  ASSERT_TRUE(encoder->copyTextureToBuffer(texture, Rect::MakeWH(1, 1), buffer));
  EXPECT_EQ(queue->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  queue->waitUntilCompleted();
  auto data = static_cast<const uint8_t*>(buffer->map());
  ASSERT_TRUE(data != nullptr);
  EXPECT_EQ((std::array<uint8_t, 4>{data[0], data[1], data[2], data[3]}), pixels);
  buffer->unmap();
}

static PFN_vkWaitForFences WaitForDiscardedAcquire = nullptr;
static VkFence ExpectedAcquireFence = VK_NULL_HANDLE;
static bool AcquireFenceWasWaited = false;
static bool LoseDeviceOnAcquireWait = false;

static VKAPI_ATTR VkResult VKAPI_CALL InspectAcquireWait(VkDevice device, uint32_t count,
                                                         const VkFence* fences, VkBool32 waitAll,
                                                         uint64_t timeout) {
  for (uint32_t i = 0; i < count; ++i) {
    if (fences[i] == ExpectedAcquireFence) {
      AcquireFenceWasWaited = true;
      if (LoseDeviceOnAcquireWait) {
        return VK_ERROR_DEVICE_LOST;
      }
    }
  }
  return WaitForDiscardedAcquire(device, count, fences, waitAll, timeout);
}

TGFX_TEST(VulkanPresentationStateTest, DiscardedAcquireWaitsForFence) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  auto queue = static_cast<VulkanCommandQueue*>(gpu->queue());
  queue->waitUntilCompleted();
  auto acquire = gpu->makeAcquireSync();
  ASSERT_NE(acquire.semaphore, VK_NULL_HANDLE);

  VkSubmitInfo submit = {};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = &acquire.semaphore;
  auto result = vkQueueSubmit(gpu->graphicsQueue(), 1, &submit, acquire.fence);
  if (result != VK_SUCCESS) {
    gpu->releaseAcquireSync(acquire, false);
    FAIL() << "Could not signal the acquisition fence";
  }
  auto outOfDate = std::make_shared<bool>(false);
  queue->scheduleAcquireWait(acquire, outOfDate);
  WaitForDiscardedAcquire = vkWaitForFences;
  ExpectedAcquireFence = acquire.fence;
  AcquireFenceWasWaited = false;
  vkWaitForFences = InspectAcquireWait;
  auto discardResult = queue->submit(nullptr);
  vkWaitForFences = WaitForDiscardedAcquire;
  WaitForDiscardedAcquire = nullptr;
  ExpectedAcquireFence = VK_NULL_HANDLE;
  EXPECT_EQ(discardResult, CommandQueue::SubmitResult::Failed);
  EXPECT_TRUE(AcquireFenceWasWaited);
  EXPECT_TRUE(*outOfDate);
}

TGFX_TEST(VulkanPresentationStateTest, DiscardedAcquireReportsDeviceLoss) {
  auto device = VulkanDevice::Make();
  if (device == nullptr) {
    GTEST_SKIP() << "Vulkan backend not available";
  }
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  gpu->queue()->waitUntilCompleted();
  auto acquire = gpu->makeAcquireSync();
#ifdef TGFX_TEST_ACCESS_PRIVATE
  const auto liveResources = gpu->resources.size();
  auto buffer = gpu->createBuffer(256, GPUBufferUsage::UNIFORM);
  EXPECT_NE(buffer, nullptr);
  buffer.reset();
  EXPECT_GT(gpu->resources.size(), liveResources);
#endif
  device->unlock();
  ASSERT_NE(acquire.fence, VK_NULL_HANDLE);

  WaitForDiscardedAcquire = vkWaitForFences;
  ExpectedAcquireFence = acquire.fence;
  LoseDeviceOnAcquireWait = true;
  vkWaitForFences = InspectAcquireWait;
  gpu->releaseAcquireSync(acquire, true);
  vkWaitForFences = WaitForDiscardedAcquire;
  LoseDeviceOnAcquireWait = false;
  ExpectedAcquireFence = VK_NULL_HANDLE;
  WaitForDiscardedAcquire = nullptr;

  EXPECT_TRUE(gpu->isContextLost());
  if (device->lockContext()) {
    device->unlock();
    FAIL() << "Lost device allowed another frame";
  }
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_LE(gpu->resources.size(), liveResources);
#endif
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
namespace {
struct CountVulkanRecordingCallbacks {
  void operator()() const {
    ++*calls;
  }

  std::shared_ptr<std::atomic<int>> calls;
};
}  // namespace

TGFX_TEST(VulkanPresentationStateTest, BorrowedQueueKeepsPlaceholderUploadInFlight) {
  ContextScope scope;
  auto hostContext = scope.getContext();
  if (hostContext == nullptr) {
    GTEST_SKIP() << "Vulkan backend not available";
  }
  auto host = static_cast<VulkanGPU*>(hostContext->gpu());
  auto device = VulkanDevice::MakeFrom(host->instance(), host->physicalDevice(), host->device(),
                                       host->graphicsQueue(), host->graphicsQueueIndex());
  ASSERT_NE(device, nullptr);
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  auto placeholder = gpu->placeholderBindings();
  EXPECT_NE(placeholder.first, VK_NULL_HANDLE);
  EXPECT_NE(placeholder.second, VK_NULL_HANDLE);
  // MakeFrom must submit the upload and return without draining the host's queue.
  EXPECT_EQ(gpu->inflightSubmissions.size(), 1u);
  if (!gpu->inflightSubmissions.empty()) {
    EXPECT_EQ(gpu->inflightSubmissions.front().uploads.size(), 1u);
  }
  gpu->queue()->waitUntilCompleted();
  EXPECT_TRUE(gpu->inflightSubmissions.empty());
  device->unlock();
}

TGFX_TEST(VulkanPresentationStateTest, RejectedSubmissionNotifiesCallbackOnce) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto queue = static_cast<VulkanCommandQueue*>(context->gpu()->queue());
  auto calls = std::make_shared<std::atomic<int>>(0);
  auto result = queue->submitWithCompletion(nullptr, CountVulkanRecordingCallbacks{calls});
  EXPECT_EQ(result, CommandQueue::SubmitResult::Failed);
  EXPECT_EQ(calls->load(), 1);
}

TGFX_TEST(VulkanPresentationStateTest, PendingSignalsAreDiscardedOnFailedSubmission) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  auto queue = static_cast<VulkanCommandQueue*>(gpu->queue());
  if (!gpu->extensions().timelineSemaphore || vkGetSemaphoreCounterValueKHR == nullptr) {
    GTEST_SKIP() << "Timeline semaphore queries not available";
  }
  queue->waitUntilCompleted();
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto commands = encoder->finish();
  ASSERT_NE(commands, nullptr);
  auto first = std::static_pointer_cast<VulkanSemaphore>(queue->insertSemaphore());
  auto second = std::static_pointer_cast<VulkanSemaphore>(queue->insertSemaphore());
  if (first == nullptr || second == nullptr) {
    queue->submit(nullptr);
    FAIL() << "Could not insert two timeline semaphores";
  }
  auto calls = std::make_shared<std::atomic<int>>(0);
  auto queueSubmit = vkQueueSubmit;
  vkQueueSubmit = RejectSubmit;
  auto result =
      queue->submitWithCompletion(std::move(commands), CountVulkanRecordingCallbacks{calls});
  vkQueueSubmit = queueSubmit;
  EXPECT_EQ(result, CommandQueue::SubmitResult::Failed);
  EXPECT_TRUE(queue->pendingSignalSemaphores.empty());
  EXPECT_EQ(calls->load(), 1);
  EXPECT_EQ(first->signalValue(), 0u);
  EXPECT_EQ(second->signalValue(), 0u);
}

TGFX_TEST(VulkanPresentationStateTest, MultiplePendingSignalsAreAllSubmitted) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  auto queue = gpu->queue();
  if (!gpu->extensions().timelineSemaphore || vkGetSemaphoreCounterValueKHR == nullptr) {
    GTEST_SKIP() << "Timeline semaphore queries not available";
  }
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto commands = encoder->finish();
  ASSERT_NE(commands, nullptr);
  auto first = std::static_pointer_cast<VulkanSemaphore>(queue->insertSemaphore());
  auto second = std::static_pointer_cast<VulkanSemaphore>(queue->insertSemaphore());
  if (first == nullptr || second == nullptr) {
    queue->submit(nullptr);
    FAIL() << "Could not insert two timeline semaphores";
  }
  ASSERT_EQ(queue->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  queue->waitUntilCompleted();
  uint64_t firstValue = 0;
  uint64_t secondValue = 0;
  ASSERT_EQ(vkGetSemaphoreCounterValueKHR(gpu->device(), first->vulkanSemaphore(), &firstValue),
            VK_SUCCESS);
  ASSERT_EQ(vkGetSemaphoreCounterValueKHR(gpu->device(), second->vulkanSemaphore(), &secondValue),
            VK_SUCCESS);
  EXPECT_EQ(firstValue, 1u);
  EXPECT_EQ(secondValue, 1u);
}

namespace {
struct VulkanShutdownHooks {
  VulkanShutdownHooks(VulkanGPU* gpu, const std::atomic<int>& calls)
      : gpu(gpu), device(gpu->device()), calls(calls) {
    Current = this;
    vkWaitForFences = WaitForFences;
    vkDeviceWaitIdle = WaitIdle;
    vkDestroyFence = DestroyFence;
  }

  ~VulkanShutdownHooks() {
    vkDestroyFence = destroyFence;
    vkDeviceWaitIdle = waitIdle;
    vkWaitForFences = waitForFences;
    Current = nullptr;
  }

  static VKAPI_ATTR VkResult VKAPI_CALL WaitForFences(VkDevice device, uint32_t count,
                                                      const VkFence* fences, VkBool32 waitAll,
                                                      uint64_t timeout) {
    auto hooks = Current;
    if (device != hooks->device) {
      return hooks->waitForFences(device, count, fences, waitAll, timeout);
    }
    if (timeout != UINT64_MAX) {
      return VK_TIMEOUT;
    }
    if (count != 1 || fences[0] != hooks->fence) {
      return hooks->waitForFences(device, count, fences, waitAll, timeout);
    }
    if (++hooks->fenceWaits == 1) {
      return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    const auto& inflight = hooks->gpu->inflightSubmissions;
    const auto& pool = hooks->gpu->fencePool;
    hooks->retainedOnRetry = inflight.size() == 1 && inflight.front().fence == hooks->fence &&
                             inflight.front().fenceLease != nullptr &&
                             std::find(pool.begin(), pool.end(), hooks->fence) == pool.end();
    hooks->callsOnRetry = hooks->calls.load();
    auto result = hooks->waitForFences(device, count, fences, waitAll, timeout);
    hooks->waitSucceeded = result == VK_SUCCESS;
    return result;
  }

  static VKAPI_ATTR VkResult VKAPI_CALL WaitIdle(VkDevice device) {
    auto hooks = Current;
    if (device == hooks->device && ++hooks->idleWaits == 1) {
      return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return hooks->waitIdle(device);
  }

  static VKAPI_ATTR void VKAPI_CALL DestroyFence(VkDevice device, VkFence fence,
                                                 const VkAllocationCallbacks* allocator) {
    auto hooks = Current;
    if (device == hooks->device && fence == hooks->fence) {
      ++hooks->fenceDestroys;
      hooks->destroyedBeforeWait |= !hooks->waitSucceeded;
    }
    hooks->destroyFence(device, fence, allocator);
  }

  VulkanGPU* gpu;
  VkDevice device;
  const std::atomic<int>& calls;
  VkFence fence = VK_NULL_HANDLE;
  int fenceWaits = 0;
  int idleWaits = 0;
  int callsOnRetry = 0;
  int fenceDestroys = 0;
  bool retainedOnRetry = false;
  bool waitSucceeded = false;
  bool destroyedBeforeWait = false;

 private:
  static inline VulkanShutdownHooks* Current = nullptr;
  PFN_vkWaitForFences waitForFences = vkWaitForFences;
  PFN_vkDeviceWaitIdle waitIdle = vkDeviceWaitIdle;
  PFN_vkDestroyFence destroyFence = vkDestroyFence;
};
}  // namespace

TGFX_TEST(VulkanPresentationStateTest, DestructionRetainsInflightWorkUntilRetrySucceeds) {
  auto device = VulkanDevice::Make();
  if (device == nullptr) {
    GTEST_SKIP() << "Vulkan backend not available";
  }
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  // Drain the asynchronous placeholder upload so the hooks see only the recording under test.
  gpu->queue()->waitUntilCompleted();
  auto surface = Surface::Make(context, 16, 16);
  if (surface == nullptr) {
    device->unlock();
    FAIL() << "Could not create a render surface";
  }
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  auto calls = std::make_shared<std::atomic<int>>(0);
  VulkanShutdownHooks hooks(gpu, *calls);
  auto submitted =
      context->submit(std::move(recording), false, nullptr, CountVulkanRecordingCallbacks{calls});
  EXPECT_EQ(gpu->inflightSubmissions.size(), 1u);
  if (gpu->inflightSubmissions.size() == 1) {
    hooks.fence = gpu->inflightSubmissions.front().fence;
  }
  surface.reset();
  device->unlock();
  device.reset();

  EXPECT_TRUE(submitted);
  EXPECT_NE(hooks.fence, VK_NULL_HANDLE);
  EXPECT_EQ(hooks.fenceWaits, 2);
  EXPECT_EQ(hooks.idleWaits, 1);
  EXPECT_TRUE(hooks.retainedOnRetry);
  EXPECT_TRUE(hooks.waitSucceeded);
  EXPECT_FALSE(hooks.destroyedBeforeWait);
  EXPECT_EQ(hooks.fenceDestroys, 1);
  EXPECT_EQ(hooks.callsOnRetry, 1);
  EXPECT_EQ(calls->load(), 1);
}
#endif

}  // namespace tgfx
