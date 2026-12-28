/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#if !defined(__EMSCRIPTEN__)
#include <thread>
#endif
#if defined(__EMSCRIPTEN__) && defined(TGFX_USE_ASYNCIFY)
#include <emscripten.h>
#endif
#include "gpu/DrawingManager.h"
#ifdef TGFX_D3D12_TEST_HOOKS
#include "gpu/d3d12/D3D12GPU.h"
#include "tgfx/gpu/d3d12/D3D12Device.h"
#endif
#include "gpu/proxies/RenderTargetProxy.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/SurfaceReadback.h"
#include "tgfx/gpu/CommandBuffer.h"
#include "tgfx/gpu/CommandEncoder.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/GPUBuffer.h"
#include "tgfx/gpu/RenderPass.h"
#include "tgfx/gpu/Texture.h"
#include "tgfx/gpu/Window.h"
#include "utils/DevicePool.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {
struct CountRecordingCompletions {
  void operator()() const {
    ++*count;
  }

  std::shared_ptr<std::atomic<int>> count;
};

class RecordingWindow final : public Window {
 public:
  RecordingWindow(std::shared_ptr<Device> device, bool* destroyed, int* presentCount,
                  size_t* presentedTargetCount)
      : Window(std::move(device)), destroyed(destroyed), presentCount(presentCount),
        presentedTargetCount(presentedTargetCount) {
  }

  ~RecordingWindow() override {
    *destroyed = true;
  }

 protected:
  std::shared_ptr<RenderTargetProxy> onCreateRenderTarget(Context* context) override {
    // The default proxy-level presentation forwards here with an empty target list (proxies
    // cannot reference themselves), so count the created targets and report them on present.
    createdTargets++;
    return RenderTargetProxy::Make(context, 16, 16, false);
  }

  void onPresent(Context*) override {
    (*presentCount)++;
    // The proxy-level presentation forwards once per presented target; report the targets
    // created since the last present instead.
    *presentedTargetCount = createdTargets;
    createdTargets = 0;
  }

 private:
  size_t createdTargets = 0;
  bool* destroyed = nullptr;
  int* presentCount = nullptr;
  size_t* presentedTargetCount = nullptr;
};
}  // namespace

TGFX_TEST(RecordingTest, BasicFlushAndSubmit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 100, 100);
  ASSERT_TRUE(surface != nullptr);

  auto canvas = surface->getCanvas();
  Paint paint;
  paint.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(50, 50), paint);

  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);

  context->submit(std::move(recording));
  EXPECT_TRUE(Baseline::Compare(surface, "RecordingTest/BasicFlushAndSubmit"));
}

TGFX_TEST(RecordingTest, MultipleRecordingsInOrder) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 100, 100);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();

  Paint paint1;
  paint1.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(50, 50), paint1);
  auto recording1 = context->flush();
  ASSERT_TRUE(recording1 != nullptr);

  Paint paint2;
  paint2.setColor(Color::Blue());
  canvas->drawRect(Rect::MakeXYWH(25, 25, 50, 50), paint2);
  auto recording2 = context->flush();
  ASSERT_TRUE(recording2 != nullptr);

  Paint paint3;
  paint3.setColor(Color::Green());
  canvas->drawRect(Rect::MakeXYWH(50, 50, 50, 50), paint3);
  auto recording3 = context->flush();
  ASSERT_TRUE(recording3 != nullptr);

  context->submit(std::move(recording1));
  context->submit(std::move(recording2));
  context->submit(std::move(recording3));
  EXPECT_TRUE(Baseline::Compare(surface, "RecordingTest/MultipleRecordingsInOrder"));
}

TGFX_TEST(RecordingTest, OutOfOrderSubmission) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 100, 100);
  ASSERT_TRUE(surface != nullptr);
  auto canvas = surface->getCanvas();

  Paint paint1;
  paint1.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(50, 50), paint1);
  auto recording1 = context->flush();
  ASSERT_TRUE(recording1 != nullptr);

  Paint paint2;
  paint2.setColor(Color::Blue());
  canvas->drawRect(Rect::MakeXYWH(25, 25, 50, 50), paint2);
  auto recording2 = context->flush();
  ASSERT_TRUE(recording2 != nullptr);

  Paint paint3;
  paint3.setColor(Color::Green());
  canvas->drawRect(Rect::MakeXYWH(50, 50, 50, 50), paint3);
  auto recording3 = context->flush();
  ASSERT_TRUE(recording3 != nullptr);

  context->submit(std::move(recording3));
  context->submit(std::move(recording1));
  context->submit(std::move(recording2));
  EXPECT_TRUE(Baseline::Compare(surface, "RecordingTest/OutOfOrderSubmission"));
}

TGFX_TEST(RecordingTest, EmptyFlush) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto recording = context->flush();
  ASSERT_TRUE(recording == nullptr);
}

TGFX_TEST(RecordingTest, EmptyRecordingNotifiesCompletion) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto recording = context->flush();
  ASSERT_TRUE(recording == nullptr);
  auto calls = std::make_shared<std::atomic<int>>(0);
  std::function<void()> completion = CountRecordingCompletions{calls};
  BackendSemaphore signal = {};
  EXPECT_FALSE(context->submit(std::move(recording), false, &signal, completion));
  EXPECT_FALSE(signal.isInitialized());
  EXPECT_EQ(calls->load(), 1);
}

// WebGL builds have no Asyncify and cannot pump the browser event loop to wait for a real GPU
// fence, so the real-fence test is omitted rather than skipped: web reference generation rejects
// skipped tests.
#if !defined(__EMSCRIPTEN__) || defined(TGFX_USE_ASYNCIFY)
namespace {
class RecordingCompletionWaiter {
 public:
  void operator()() {
    std::lock_guard<std::mutex> lock(mutex);
    ++calls;
    condition.notify_all();
  }

  bool wait(std::chrono::seconds timeout) {
    auto deadline = std::chrono::steady_clock::now() + timeout;
#if defined(__EMSCRIPTEN__) && defined(TGFX_USE_ASYNCIFY)
    // The WebGPU callback is delivered by the browser event loop, not another WASM thread.
    while (count() == 0 && std::chrono::steady_clock::now() < deadline) {
      emscripten_sleep(0);
    }
    return count() != 0;
#else
    std::unique_lock<std::mutex> lock(mutex);
    while (calls == 0 && condition.wait_until(lock, deadline) != std::cv_status::timeout) {
    }
    return calls != 0;
#endif
  }

  int count() {
    std::lock_guard<std::mutex> lock(mutex);
    return calls;
  }

 private:
  std::mutex mutex;
  std::condition_variable condition;
  int calls = 0;
};
}  // namespace

TGFX_TEST(RecordingTest, CompletionInvokesCallbackOnce) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto backend = context->backend();
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);

  auto waiter = std::make_shared<RecordingCompletionWaiter>();
  ASSERT_TRUE(context->submit(std::move(recording), false, nullptr,
                              std::bind(&RecordingCompletionWaiter::operator(), waiter)));
  if (backend == Backend::OpenGL && waiter->count() == 0) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (waiter->count() == 0 && std::chrono::steady_clock::now() < deadline) {
#if defined(__EMSCRIPTEN__) && defined(TGFX_USE_ASYNCIFY)
      emscripten_sleep(0);
#elif !defined(__EMSCRIPTEN__)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
#endif
      context->checkAsyncWorkCompletion();
    }
  }
  ASSERT_TRUE(waiter->wait(std::chrono::seconds(5)));
  EXPECT_EQ(waiter->count(), 1);
  context->checkAsyncWorkCompletion();
  context->gpu()->queue()->waitUntilCompleted();
  EXPECT_EQ(waiter->count(), 1);
}
#endif

#ifdef TGFX_D3D12_TEST_HOOKS
TGFX_TEST(RecordingTest, D3D12CompletionEndsWhenFrameSignalFails) {
  auto device = D3D12Device::MakeWarp();
  if (device == nullptr) {
    GTEST_SKIP() << "D3D12 WARP not available";
  }
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  struct UnlockContext {
    void operator()(Device* device) const {
      device->unlock();
    }
  };
  std::unique_ptr<Device, UnlockContext> lockedDevice(device.get());
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);

  auto waiter = std::make_shared<RecordingCompletionWaiter>();
  auto fence = gpu->frameFence();
  BackendSemaphore signal = {};
  gpu->failNextFrameFenceSignalForTesting();
  EXPECT_TRUE(context->submit(std::move(recording), false, &signal,
                              std::bind(&RecordingCompletionWaiter::operator(), waiter)));
  auto targetValue = gpu->lastSignalledFenceValue();
  EXPECT_FALSE(signal.isInitialized());
  EXPECT_TRUE(gpu->isContextLost());
  EXPECT_TRUE(SUCCEEDED(gpu->device()->GetDeviceRemovedReason()));
  EXPECT_LT(fence->GetCompletedValue(), targetValue);
  EXPECT_EQ(waiter->count(), 1);

  gpu->queue()->waitUntilCompleted();
  EXPECT_TRUE(SUCCEEDED(gpu->device()->GetDeviceRemovedReason()));
  EXPECT_GE(fence->GetCompletedValue(), targetValue);
  EXPECT_EQ(waiter->count(), 1);
}
#endif

TGFX_TEST(RecordingTest, FlushAndSubmitWithSync) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 100, 100);
  ASSERT_TRUE(surface != nullptr);

  auto canvas = surface->getCanvas();
  Paint paint;
  paint.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(50, 50), paint);

  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);

  context->submit(std::move(recording), true);
  EXPECT_TRUE(Baseline::Compare(surface, "RecordingTest/FlushAndSubmitWithSync"));
}

TGFX_TEST(RecordingTest, FlushAndSubmitHelper) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 100, 100);
  ASSERT_TRUE(surface != nullptr);

  auto canvas = surface->getCanvas();
  Paint paint;
  paint.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(50, 50), paint);

  bool flushed = context->flushAndSubmit();
  ASSERT_TRUE(flushed);

  flushed = context->flushAndSubmit();
  ASSERT_FALSE(flushed);
  EXPECT_TRUE(Baseline::Compare(surface, "RecordingTest/FlushAndSubmitHelper"));
}

TGFX_TEST(RecordingTest, MultipleDrawingBuffers) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface1 = Surface::Make(context, 100, 100);
  ASSERT_TRUE(surface1 != nullptr);
  auto canvas1 = surface1->getCanvas();

  auto surface2 = Surface::Make(context, 100, 100);
  ASSERT_TRUE(surface2 != nullptr);
  auto canvas2 = surface2->getCanvas();

  Paint paint1;
  paint1.setColor(Color::Red());
  canvas1->drawRect(Rect::MakeWH(50, 50), paint1);

  Paint paint2;
  paint2.setColor(Color::Blue());
  canvas2->drawRect(Rect::MakeWH(50, 50), paint2);

  auto recording1 = context->flush();
  ASSERT_TRUE(recording1 != nullptr);

  Paint paint3;
  paint3.setColor(Color::Green());
  canvas1->drawRect(Rect::MakeXYWH(25, 25, 50, 50), paint3);

  auto recording2 = context->flush();
  ASSERT_TRUE(recording2 != nullptr);

  context->submit(std::move(recording1));
  context->submit(std::move(recording2));
  EXPECT_TRUE(Baseline::Compare(surface1, "RecordingTest/MultipleDrawingBuffers_surface1"));
  EXPECT_TRUE(Baseline::Compare(surface2, "RecordingTest/MultipleDrawingBuffers_surface2"));
}

TGFX_TEST(RecordingTest, RecordingWithSemaphore) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto surface = Surface::Make(context, 100, 100);
  ASSERT_TRUE(surface != nullptr);

  auto canvas = surface->getCanvas();
  Paint paint;
  paint.setColor(Color::Red());
  canvas->drawRect(Rect::MakeWH(50, 50), paint);

  BackendSemaphore signalSemaphore = {};
  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);
  EXPECT_TRUE(context->submit(std::move(recording), false, &signalSemaphore));
  EXPECT_TRUE(Baseline::Compare(surface, "RecordingTest/RecordingWithSemaphore"));
}

TGFX_TEST(RecordingTest, RetainsWindowAndCoalescesSharedPresentation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  bool destroyed = false;
  int presentCount = 0;
  size_t presentedTargetCount = 0;
  auto window = std::make_shared<RecordingWindow>(DevicePool::Make(), &destroyed, &presentCount,
                                                  &presentedTargetCount);
  auto firstSurface = Surface::MakeFrom(context, window);
  auto secondSurface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(firstSurface != nullptr);
  ASSERT_TRUE(secondSurface != nullptr);
  firstSurface->getCanvas()->clear(Color::Red());
  secondSurface->getCanvas()->clear(Color::Blue());

  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);
  firstSurface = nullptr;
  secondSurface = nullptr;
  window = nullptr;
  EXPECT_FALSE(destroyed);

  context->submit(std::move(recording), true);
  EXPECT_EQ(presentCount, 1);
  // Both surfaces share the window's current target (unified frame acquisition), so
  // one presentation delivers the batch's frame.
  EXPECT_EQ(presentedTargetCount, 1u);
  EXPECT_TRUE(destroyed);
}

TGFX_TEST(RecordingTest, EarlyDestroyedWindowDoesNotLeakDevice) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto device = DevicePool::Make();
  ASSERT_EQ(context->device(), device.get());

  for (bool submit : {false, true}) {
    bool closed = false;
    bool destroyed = false;
    int closedPresents = 0;
    int presents = 0;
    size_t closedTargets = 0;
    size_t targets = 0;
    auto first =
        std::make_shared<RecordingWindow>(device, &closed, &closedPresents, &closedTargets);
    auto second = std::make_shared<RecordingWindow>(device, &destroyed, &presents, &targets);
    auto firstSurface = Surface::MakeFrom(context, first);
    auto secondSurface = Surface::MakeFrom(context, second);
    ASSERT_NE(firstSurface, nullptr);
    ASSERT_NE(secondSurface, nullptr);
    if (submit) {
      firstSurface->getCanvas()->clear(Color::Red());
    }
    secondSurface->getCanvas()->clear(Color::Blue());
    firstSurface.reset();
    first.reset();
    EXPECT_TRUE(closed);

    auto recording = context->flush();
    ASSERT_NE(recording, nullptr);
    secondSurface.reset();
    second.reset();
    EXPECT_FALSE(destroyed);
    EXPECT_EQ(context->flush(), nullptr);
    if (submit) {
      EXPECT_TRUE(context->submit(std::move(recording), true));
    } else {
      recording.reset();
    }
    EXPECT_TRUE(destroyed);
    EXPECT_EQ(closedPresents, 0);
    EXPECT_EQ(presents, submit ? 1 : 0);
  }
}

namespace {
class TestCommandEncoder final : public CommandEncoder {
 public:
  TestCommandEncoder(GPU* gpu, bool finishSucceeds, bool copySucceeds = true)
      : gpu_(gpu), finishSucceeds(finishSucceeds), copySucceeds(copySucceeds) {
  }

  GPU* gpu() const override {
    return gpu_;
  }

  void copyTextureToTexture(std::shared_ptr<Texture>, const Rect&, std::shared_ptr<Texture>,
                            const Point&) override {
  }

  bool copyTextureToBuffer(std::shared_ptr<Texture>, const Rect&, std::shared_ptr<GPUBuffer>,
                           size_t, size_t) override {
    return copySucceeds;
  }

  void generateMipmapsForTexture(std::shared_ptr<Texture>) override {
  }

 protected:
  std::shared_ptr<RenderPass> onBeginRenderPass(const RenderPassDescriptor&) override {
    return nullptr;
  }

  std::shared_ptr<CommandBuffer> onFinish() override {
    return finishSucceeds ? std::make_shared<CommandBuffer>() : nullptr;
  }

 private:
  GPU* gpu_ = nullptr;
  bool finishSucceeds = false;
  bool copySucceeds = true;
};
}  // namespace

// MSVC has no equivalent of clang's -fno-access-control. This test inspects the current drawing
// buffer to inject encoding failures, so it only runs where the test target enables private access.
#ifdef TGFX_TEST_ACCESS_PRIVATE
TGFX_TEST(RecordingTest, ReadbackPublishesOnlyAfterFinish) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::Make(context, 8, 8);
  ASSERT_TRUE(surface != nullptr);
  auto readback = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(readback != nullptr);
  auto drawingBuffer = context->drawingManager()->currentBuffer;
  ASSERT_TRUE(drawingBuffer != nullptr);

  auto failedCommandBuffer =
      drawingBuffer->encode(std::make_shared<TestCommandEncoder>(context->gpu(), false));
  EXPECT_EQ(failedCommandBuffer, nullptr);
  drawingBuffer->completeSubmission(false);
  drawingBuffer->reset();
  EXPECT_EQ(readback->status(context), ReadbackStatus::Failed);
  EXPECT_EQ(readback->getGPUBuffer(context), nullptr);

  auto published = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(published != nullptr);
  drawingBuffer = context->drawingManager()->currentBuffer;
  ASSERT_TRUE(drawingBuffer != nullptr);
  auto commandBuffer =
      drawingBuffer->encode(std::make_shared<TestCommandEncoder>(context->gpu(), true));
  ASSERT_TRUE(commandBuffer != nullptr);
  drawingBuffer->completeSubmission(true);
  EXPECT_TRUE(published->getGPUBuffer(context) != nullptr);
  drawingBuffer->reset();

  auto copyFailed = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(copyFailed != nullptr);
  drawingBuffer = context->drawingManager()->currentBuffer;
  ASSERT_TRUE(drawingBuffer != nullptr);
  commandBuffer =
      drawingBuffer->encode(std::make_shared<TestCommandEncoder>(context->gpu(), true, false));
  ASSERT_TRUE(commandBuffer != nullptr);
  drawingBuffer->completeSubmission(true);
  drawingBuffer->reset();
  EXPECT_EQ(copyFailed->status(context), ReadbackStatus::Failed);
  EXPECT_EQ(copyFailed->getGPUBuffer(context), nullptr);

  auto rejected = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(rejected != nullptr);
  drawingBuffer = context->drawingManager()->currentBuffer;
  ASSERT_TRUE(drawingBuffer != nullptr);
  commandBuffer = drawingBuffer->encode(std::make_shared<TestCommandEncoder>(context->gpu(), true));
  ASSERT_TRUE(commandBuffer != nullptr);
  drawingBuffer->completeSubmission(false);
  drawingBuffer->reset();
  EXPECT_EQ(rejected->status(context), ReadbackStatus::Failed);
  EXPECT_EQ(rejected->getGPUBuffer(context), nullptr);
}
#endif

}  // namespace tgfx
