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

static std::shared_ptr<CommandBuffer> RecordClear(VulkanGPU* gpu,
                                                  const std::shared_ptr<Texture>& texture) {
  auto encoder = gpu->createCommandEncoder();
  if (encoder == nullptr) {
    return nullptr;
  }
  auto pass = encoder->beginRenderPass(RenderPassDescriptor(texture, LoadAction::Clear));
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

  auto abandoned = RecordClear(gpu, texture);
  ASSERT_TRUE(abandoned != nullptr);
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_UNDEFINED);
  auto submitted = RecordClear(gpu, texture);
  ASSERT_TRUE(submitted != nullptr);
  EXPECT_EQ(gpu->queue()->submit(std::move(submitted)), CommandQueue::SubmitResult::Submitted);
  abandoned.reset();
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_GENERAL);
  gpu->queue()->waitUntilCompleted();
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
  commands = RecordClear(gpu, texture);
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

static PFN_vkWaitForFences WaitForDiscardedAcquire = nullptr;
static VkFence ExpectedAcquireFence = VK_NULL_HANDLE;
static bool AcquireFenceWasWaited = false;

static VKAPI_ATTR VkResult VKAPI_CALL InspectAcquireWait(VkDevice device, uint32_t count,
                                                         const VkFence* fences, VkBool32 waitAll,
                                                         uint64_t timeout) {
  for (uint32_t i = 0; i < count; ++i) {
    if (fences[i] == ExpectedAcquireFence) {
      AcquireFenceWasWaited = true;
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

#ifdef TGFX_TEST_ACCESS_PRIVATE
namespace {
struct CountVulkanRecordingCallbacks {
  void operator()() const {
    ++*calls;
  }

  std::shared_ptr<std::atomic<int>> calls;
};
}  // namespace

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

static VKAPI_ATTR VkResult VKAPI_CALL RejectCloseFenceWait(VkDevice, uint32_t, const VkFence*,
                                                           VkBool32, uint64_t timeout) {
  return timeout == UINT64_MAX ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_TIMEOUT;
}

static VKAPI_ATTR VkResult VKAPI_CALL RejectCloseDeviceWait(VkDevice) {
  return VK_ERROR_OUT_OF_HOST_MEMORY;
}

TGFX_TEST(VulkanPresentationStateTest, CloseRetainsInflightWorkUntilRetrySucceeds) {
  auto device = VulkanDevice::Make();
  if (device == nullptr) {
    GTEST_SKIP() << "Vulkan backend not available";
  }
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<VulkanGPU*>(context->gpu());
  auto surface = Surface::Make(context, 16, 16);
  if (surface == nullptr) {
    device->unlock();
    FAIL() << "Could not create a render surface";
  }
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  auto calls = std::make_shared<std::atomic<int>>(0);
  auto waitFences = std::exchange(vkWaitForFences, RejectCloseFenceWait);
  auto submitted =
      context->submit(std::move(recording), false, nullptr, CountVulkanRecordingCallbacks{calls});
  surface.reset();
  device->unlock();

  auto waitIdle = std::exchange(vkDeviceWaitIdle, RejectCloseDeviceWait);
  auto closed = device->close();
  vkDeviceWaitIdle = waitIdle;
  vkWaitForFences = waitFences;

  EXPECT_TRUE(submitted);
  ASSERT_FALSE(closed);
  EXPECT_EQ(calls->load(), 1);
  EXPECT_NE(gpu->device(), VK_NULL_HANDLE);
  ASSERT_EQ(gpu->inflightSubmissions.size(), 1u);
  const auto& active = gpu->inflightSubmissions.front();
  ASSERT_NE(active.fenceLease, nullptr);
  EXPECT_EQ(active.fenceLease->fence, active.fence);
  for (auto fence : gpu->fencePool) {
    EXPECT_NE(fence, active.fence);
  }
  auto reopened = device->lockContext();
  EXPECT_EQ(reopened, nullptr);
  if (reopened != nullptr) {
    device->unlock();
  }
  EXPECT_TRUE(device->close());
  EXPECT_TRUE(device->close());
  EXPECT_EQ(calls->load(), 1);
}
#endif

}  // namespace tgfx
