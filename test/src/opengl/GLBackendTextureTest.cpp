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
#include "gpu/opengl/GLSemaphore.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Backend.h"
#include "tgfx/gpu/CommandEncoder.h"
#include "tgfx/gpu/RenderPass.h"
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

static std::shared_ptr<CommandBuffer> MakeEmptyGLCommands(GLGPU* gpu) {
  auto encoder = gpu->createCommandEncoder();
  return encoder == nullptr ? nullptr : encoder->finish();
}

static bool SupportsGLSemaphores(const GLFunctions* gl) {
  return gl->fenceSync != nullptr && gl->deleteSync != nullptr && gl->waitSync != nullptr;
}

TGFX_TEST(GLCommandQueueTest, MultipleSignalsAreDeferredUntilSubmit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  if (!SupportsGLSemaphores(gpu->functions())) {
    GTEST_SKIP() << "OpenGL semaphores are not supported";
  }
  auto commands = MakeEmptyGLCommands(gpu);
  ASSERT_NE(commands, nullptr);
  auto queue = gpu->queue();
  auto first = queue->insertSemaphore();
  auto second = queue->insertSemaphore();
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_FALSE(first->getBackendSemaphore().isInitialized());
  EXPECT_FALSE(second->getBackendSemaphore().isInitialized());
  EXPECT_EQ(queue->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  EXPECT_TRUE(first->getBackendSemaphore().isInitialized());
  EXPECT_TRUE(second->getBackendSemaphore().isInitialized());
  queue->waitUntilCompleted();
}

TGFX_TEST(GLCommandQueueTest, DiscardedSubmissionDropsPendingSignals) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  if (!SupportsGLSemaphores(gpu->functions())) {
    GTEST_SKIP() << "OpenGL semaphores are not supported";
  }
  auto commands = MakeEmptyGLCommands(gpu);
  ASSERT_NE(commands, nullptr);
  auto queue = gpu->queue();
  auto first = queue->insertSemaphore();
  auto second = queue->insertSemaphore();
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(queue->submit(nullptr), CommandQueue::SubmitResult::Failed);
  EXPECT_EQ(queue->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  EXPECT_FALSE(first->getBackendSemaphore().isInitialized());
  EXPECT_FALSE(second->getBackendSemaphore().isInitialized());
  queue->waitUntilCompleted();
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
namespace {
struct ScopedGLFenceFailure {
  explicit ScopedGLFenceFailure(GLFunctions* functions, int precedingCalls = 0)
      : gl(functions), originalFenceSync(gl->fenceSync), callsBeforeFailure(precedingCalls) {
    Current = this;
    gl->fenceSync = FenceSync;
  }

  ~ScopedGLFenceFailure() {
    gl->fenceSync = originalFenceSync;
    Current = nullptr;
  }

  static void* GL_FUNCTION_TYPE FenceSync(unsigned condition, unsigned flags) {
    if (Current->calls++ == Current->callsBeforeFailure) {
      return nullptr;
    }
    return Current->originalFenceSync(condition, flags);
  }

  GLFunctions* gl;
  GLFenceSync* originalFenceSync;
  int callsBeforeFailure;
  int calls = 0;
  static inline ScopedGLFenceFailure* Current = nullptr;
};

struct CountGLRecordingCallbacks {
  void operator()() const {
    ++*count;
  }

  int* count = nullptr;
};

struct GLLossDuringFlush {
  static void GL_FUNCTION_TYPE Flush() {
    originalFlush();
    std::thread lossThread(&GLCommandQueue::abandonPendingWork, queue);
    lossThread.join();
  }

  static GLFlush* originalFlush;
  static GLCommandQueue* queue;
};
GLFlush* GLLossDuringFlush::originalFlush = nullptr;
GLCommandQueue* GLLossDuringFlush::queue = nullptr;
}  // namespace

TGFX_TEST(GLCommandQueueTest, DiscardedSubmissionResetsStateCache) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto texture =
      gpu->createTexture({16, 16, PixelFormat::RGBA_8888, false, 1,
                          TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING});
  ASSERT_NE(texture, nullptr);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto renderPass = encoder->beginRenderPass(RenderPassDescriptor(texture));
  ASSERT_NE(renderPass, nullptr);
  renderPass->end();
  EXPECT_NE(gpu->state()->drawFramebuffer, INVALID_VALUE);
  EXPECT_EQ(gpu->queue()->submit(nullptr), CommandQueue::SubmitResult::Failed);
  EXPECT_EQ(gpu->state()->drawFramebuffer, INVALID_VALUE);
  EXPECT_EQ(gpu->state()->readFramebuffer, INVALID_VALUE);
}

TGFX_TEST(GLCommandQueueTest, PartialFenceFailurePreservesTargetSignal) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto gl = gpu->interface->_functions.get();
  if (!SupportsGLSemaphores(gl)) {
    GTEST_SKIP() << "OpenGL semaphores are not supported";
  }
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->clear(Color::Green());
  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);
  auto failed = gpu->queue()->insertSemaphore();
  ASSERT_NE(failed, nullptr);

  BackendSemaphore signal = {};
  {
    ScopedGLFenceFailure failure(gl);
    EXPECT_TRUE(context->submit(std::move(recording), true, &signal));
    EXPECT_EQ(failure.calls, 2);
  }
  EXPECT_FALSE(failed->getBackendSemaphore().isInitialized());
  EXPECT_NE(gpu->importBackendSemaphore(signal), nullptr);
}

TGFX_TEST(GLCommandQueueTest, FailedTargetSignalIsNotExported) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto gl = gpu->interface->_functions.get();
  if (!SupportsGLSemaphores(gl)) {
    GTEST_SKIP() << "OpenGL semaphores are not supported";
  }
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->clear(Color::Green());
  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);
  auto first = gpu->queue()->insertSemaphore();
  ASSERT_NE(first, nullptr);

  BackendSemaphore signal = {};
  ScopedGLFenceFailure failure(gl, 1);
  EXPECT_TRUE(context->submit(std::move(recording), true, &signal));
  EXPECT_EQ(failure.calls, 2);
  EXPECT_TRUE(first->getBackendSemaphore().isInitialized());
  EXPECT_FALSE(signal.isInitialized());
}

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

  EXPECT_EQ(result, CommandQueue::SubmitResult::SubmittedWithoutOutputs);
  EXPECT_EQ(calls, 1);
  EXPECT_TRUE(queue->pendingCompletions.empty());
  queue->waitUntilCompleted();
  device->unlock();
  device.reset();
  EXPECT_EQ(calls, 1);
}
#endif

}  // namespace tgfx
