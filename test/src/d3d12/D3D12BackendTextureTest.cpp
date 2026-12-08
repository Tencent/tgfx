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

#include <utility>
#include "gpu/d3d12/D3D12GPU.h"
#include "gpu/d3d12/D3D12Semaphore.h"
#include "tgfx/gpu/Backend.h"
#include "tgfx/gpu/Texture.h"
#include "tgfx/gpu/d3d12/D3D12Types.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(D3D12BackendTextureTest, LogicalSize) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  ASSERT_TRUE(gpu != nullptr);

  const int physicalSize = 200;
  const int logicalSize = 100;

  TextureDescriptor descriptor(physicalSize, physicalSize, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto texture = gpu->createTexture(descriptor);
  ASSERT_TRUE(texture != nullptr);

  {
    auto backendTexture = texture->getBackendTexture();
    D3D12TextureInfo info = {};
    ASSERT_TRUE(backendTexture.getD3D12TextureInfo(&info));
    BackendTexture logicalTexture(info, logicalSize, logicalSize);
    auto imported = gpu->importBackendTexture(
        logicalTexture, TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING, false);
    ASSERT_TRUE(imported != nullptr);
    EXPECT_EQ(imported->width(), logicalSize);
    EXPECT_EQ(imported->height(), logicalSize);
    auto roundTrip = imported->getBackendTexture();
    ASSERT_TRUE(roundTrip.isValid());
    EXPECT_EQ(roundTrip.width(), logicalSize);
    EXPECT_EQ(roundTrip.height(), logicalSize);
  }

  {
    auto backendRenderTarget = texture->getBackendRenderTarget();
    D3D12TextureInfo info = {};
    ASSERT_TRUE(backendRenderTarget.getD3D12TextureInfo(&info));
    BackendRenderTarget logicalRenderTarget(info, logicalSize, logicalSize);
    auto imported = gpu->importBackendRenderTarget(logicalRenderTarget);
    ASSERT_TRUE(imported != nullptr);
    EXPECT_EQ(imported->width(), logicalSize);
    EXPECT_EQ(imported->height(), logicalSize);
    auto roundTrip = imported->getBackendRenderTarget();
    ASSERT_TRUE(roundTrip.isValid());
    EXPECT_EQ(roundTrip.width(), logicalSize);
    EXPECT_EQ(roundTrip.height(), logicalSize);
  }
}

TGFX_TEST(D3D12BackendTextureTest, ReadbackWaitsForSubmittedCopy) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  TextureDescriptor descriptor(1, 1, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT);
  auto texture = gpu->createTexture(descriptor);
  auto buffer = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  ASSERT_TRUE(texture != nullptr);
  ASSERT_TRUE(buffer != nullptr);
  EXPECT_FALSE(buffer->isReady());

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  auto pass = encoder->beginRenderPass(RenderPassDescriptor(texture, LoadAction::Clear));
  ASSERT_TRUE(pass != nullptr);
  pass->end();
  ASSERT_TRUE(encoder->copyTextureToBuffer(texture, Rect::MakeWH(1, 1), buffer, 0, 256));
  auto commands = encoder->finish();
  ASSERT_TRUE(commands != nullptr);

  ComPtr<ID3D12Fence> fence;
  ASSERT_TRUE(
      SUCCEEDED(gpu->device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));
  auto dependency = D3D12Semaphore::MakeFrom(gpu, fence, 1);
  ASSERT_TRUE(dependency != nullptr);
  auto queue = gpu->queue();
  queue->waitSemaphore(std::move(dependency));
  auto result = queue->submit(std::move(commands));
  EXPECT_EQ(result, CommandQueue::SubmitResult::Submitted);
  EXPECT_FALSE(buffer->isReady());
  if (auto pixels = buffer->map()) {
    buffer->unmap();
    ADD_FAILURE() << "Readback was mapped before the GPU wrote it";
  }
  ASSERT_TRUE(SUCCEEDED(fence->Signal(1)));
  queue->waitUntilCompleted();
  EXPECT_TRUE(buffer->isReady());
  auto pixels = buffer->map();
  ASSERT_TRUE(pixels != nullptr);
  buffer->unmap();
}

}  // namespace tgfx
