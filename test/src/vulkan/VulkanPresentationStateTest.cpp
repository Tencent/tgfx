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
#include "gpu/vulkan/VulkanPresentationState.h"
#include "gpu/vulkan/VulkanTexture.h"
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

TGFX_TEST(VulkanPresentationStateTest, AbandonedEncoderRestoresTrackedLayout) {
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

  {
    auto encoder = gpu->createCommandEncoder();
    ASSERT_TRUE(encoder != nullptr);
    RenderPassDescriptor renderPassDescriptor(texture, LoadAction::Clear, StoreAction::Store,
                                              PMColor::Transparent());
    auto renderPass = encoder->beginRenderPass(renderPassDescriptor);
    ASSERT_TRUE(renderPass != nullptr);
    renderPass->end();
    renderPass = nullptr;
    // Recording the transition updates the tracked layout before the commands reach the GPU.
    EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_GENERAL);
  }

  // The encoder was dropped without finishing, so its command buffer never executes and the
  // tracked layout has to return to the layout the image still has.
  gpu->processUnreferencedResources();
  EXPECT_EQ(texture->currentLayout(), VK_IMAGE_LAYOUT_UNDEFINED);
}

}  // namespace tgfx
