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

#include "gpu/DrawingManager.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/vulkan/VulkanGPU.h"
#include "gpu/vulkan/VulkanTexture.h"
#include "tgfx/gpu/CommandEncoder.h"
#include "tgfx/gpu/CommandQueue.h"
#include "tgfx/gpu/RenderPass.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {
// Inspect the barrier emitted for one image. Correct pixels alone cannot establish
// that the dependency was present, especially with a software Vulkan driver.
struct ImageBarrier {
  VkImage image = VK_NULL_HANDLE;
  VkImageLayout destination = VK_IMAGE_LAYOUT_UNDEFINED;
  VkImageLayout source = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags stages = 0;
  VkAccessFlags access = 0;
};

static PFN_vkCmdPipelineBarrier OriginalBarrier = nullptr;
static thread_local ImageBarrier* WatchedBarrier = nullptr;

static VKAPI_ATTR void VKAPI_CALL
InspectBarrier(VkCommandBuffer command, VkPipelineStageFlags src, VkPipelineStageFlags dst,
               VkDependencyFlags flags, uint32_t memoryCount, const VkMemoryBarrier* memory,
               uint32_t bufferCount, const VkBufferMemoryBarrier* buffers, uint32_t imageCount,
               const VkImageMemoryBarrier* images) {
  for (uint32_t i = 0; WatchedBarrier && i < imageCount; ++i) {
    const auto& barrier = images[i];
    if (barrier.image == WatchedBarrier->image &&
        barrier.newLayout == WatchedBarrier->destination) {
      WatchedBarrier->source = barrier.oldLayout;
      WatchedBarrier->stages = src;
      WatchedBarrier->access = barrier.srcAccessMask;
    }
  }
  OriginalBarrier(command, src, dst, flags, memoryCount, memory, bufferCount, buffers, imageCount,
                  images);
}

struct BarrierCapture {
  explicit BarrierCapture(ImageBarrier* barrier) {
    WatchedBarrier = barrier;
    OriginalBarrier = vkCmdPipelineBarrier;
    vkCmdPipelineBarrier = InspectBarrier;
  }
  ~BarrierCapture() {
    vkCmdPipelineBarrier = OriginalBarrier;
    WatchedBarrier = nullptr;
  }
};

void CheckSampledAttachment(int samples) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  if (samples > 1 && context->gpu()->getSampleCount(samples, PixelFormat::RGBA_8888) <= 1) {
    GTEST_SKIP() << "MSAA unavailable";
  }
  auto manager = context->drawingManager();
  auto source = RenderTargetProxy::Make(context, 16, 16, false, samples);
  auto dest = RenderTargetProxy::Make(context, 16, 16, false);
  ASSERT_TRUE(source && dest);
  manager->addOpsRenderTask(source, {}, PMColor::Red());
  ASSERT_TRUE(context->flushAndSubmit(true));
  auto target = source->getRenderTarget();
  ASSERT_NE(target, nullptr);
  auto texture = std::static_pointer_cast<VulkanTexture>(target->getSampleTexture());
  ASSERT_NE(texture, nullptr);
  ASSERT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_GENERAL);

  // Sampling does not update the encoder's layout table. The next clear must still
  // synchronize the sampled image, whether it is a color or resolve attachment.
  auto effect = TextureEffect::Make(context->drawingAllocator(), source->asTextureProxy());
  ASSERT_TRUE(manager->fillRTWithFP(dest, std::move(effect), 0));
  manager->addOpsRenderTask(source, {}, PMColor::Blue());
  ImageBarrier barrier = {texture->vulkanImage(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  {
    BarrierCapture capture(&barrier);
    ASSERT_TRUE(context->flushAndSubmit(true));
  }
  EXPECT_EQ(barrier.source, VK_IMAGE_LAYOUT_GENERAL);
  EXPECT_NE(barrier.stages & VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u);
  EXPECT_NE(barrier.access & VK_ACCESS_SHADER_READ_BIT, 0u);
}
}  // namespace

TGFX_TEST(VulkanResourceReuseTest, SampledColorAttachment) {
  CheckSampledAttachment(1);
}

TGFX_TEST(VulkanResourceReuseTest, SampledResolveAttachment) {
  CheckSampledAttachment(4);
}

TGFX_TEST(VulkanResourceReuseTest, ConsecutiveCopies) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  TextureDescriptor descriptor(16, 16, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto source = gpu->createTexture(descriptor);
  auto intermediate = std::static_pointer_cast<VulkanTexture>(gpu->createTexture(descriptor));
  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(source && intermediate && encoder);
  auto pass = encoder->beginRenderPass(RenderPassDescriptor(source, LoadAction::Clear));
  ASSERT_NE(pass, nullptr);
  pass->end();
  auto bounds = Rect::MakeWH(16, 16);
  encoder->copyTextureToTexture(source, bounds, intermediate, Point::Zero());
  ImageBarrier barrier = {intermediate->vulkanImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
  {
    BarrierCapture capture(&barrier);
    encoder->copyTextureToTexture(intermediate, bounds, source, Point::Zero());
  }
  EXPECT_EQ(barrier.source, VK_IMAGE_LAYOUT_GENERAL);
  EXPECT_NE(barrier.stages & VK_PIPELINE_STAGE_TRANSFER_BIT, 0u);
  EXPECT_NE(barrier.access & VK_ACCESS_TRANSFER_WRITE_BIT, 0u);
  ASSERT_EQ(gpu->queue()->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  gpu->queue()->waitUntilCompleted();
}
}  // namespace tgfx
