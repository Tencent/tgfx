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

#include <thread>
#include <utility>
#include "gpu/opengl/GLGPU.h"
#include "tgfx/gpu/Backend.h"
#include "tgfx/gpu/CommandEncoder.h"
#include "tgfx/gpu/Texture.h"
#include "tgfx/gpu/opengl/GLDevice.h"
#include "tgfx/gpu/opengl/GLTypes.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(GLBackendTextureTest, LogicalSize) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "OpenGL backend not available";
  }
  auto gpu = static_cast<GLGPU*>(context->gpu());
  ASSERT_TRUE(gpu != nullptr);

  const int physicalSize = 200;
  const int logicalSize = 100;

  TextureDescriptor descriptor(physicalSize, physicalSize, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto texture = gpu->createTexture(descriptor);
  ASSERT_TRUE(texture != nullptr);

  {
    auto backendTexture = texture->getBackendTexture();
    GLTextureInfo info = {};
    ASSERT_TRUE(backendTexture.getGLTextureInfo(&info));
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
    GLFrameBufferInfo info = {};
    ASSERT_TRUE(backendRenderTarget.getGLFramebufferInfo(&info));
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

#ifdef TGFX_TEST_ACCESS_PRIVATE
namespace {
struct CountGLRecordingCallbacks {
  void operator()() const {
    ++*count;
  }

  int* count = nullptr;
};

struct GLLossDuringFlush {
  static void GL_FUNCTION_TYPE Flush() {
    originalFlush();
    std::thread lossThread(&GLCommandQueue::abandonCompletions, queue);
    lossThread.join();
  }

  static GLFlush* originalFlush;
  static GLCommandQueue* queue;
};
GLFlush* GLLossDuringFlush::originalFlush = nullptr;
GLCommandQueue* GLLossDuringFlush::queue = nullptr;
}  // namespace

TGFX_TEST(GLBackendTextureTest, AbandonDuringSubmitDoesNotLeavePendingCallback) {
  auto device = GLDevice::Make();
  if (device == nullptr) {
    GTEST_SKIP() << "OpenGL backend not available";
  }
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto queue = static_cast<GLCommandQueue*>(gpu->queue());
  auto encoder = gpu->createCommandEncoder();
  auto commands = encoder == nullptr ? nullptr : encoder->finish();
  if (commands == nullptr) {
    device->unlock();
    FAIL() << "Could not encode a command buffer";
  }
  auto gl = gpu->interface->_functions.get();
  GLLossDuringFlush::queue = queue;
  GLLossDuringFlush::originalFlush = std::exchange(gl->flush, GLLossDuringFlush::Flush);
  int calls = 0;
  auto result = queue->submitWithCompletion(std::move(commands), CountGLRecordingCallbacks{&calls});
  gl->flush = GLLossDuringFlush::originalFlush;
  GLLossDuringFlush::originalFlush = nullptr;
  GLLossDuringFlush::queue = nullptr;

  EXPECT_EQ(result, CommandQueue::SubmitResult::Submitted);
  EXPECT_EQ(calls, 1);
  EXPECT_TRUE(queue->pendingCompletions.empty());
  queue->waitUntilCompleted();
  device->unlock();
  device.reset();
  EXPECT_EQ(calls, 1);
}
#endif

}  // namespace tgfx
