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
#include <vector>
#if !defined(__EMSCRIPTEN__)
#include <thread>
#endif
#if defined(__EMSCRIPTEN__) && defined(TGFX_USE_ASYNCIFY)
#include <emscripten.h>
#endif
#include "core/images/TextureImage.h"
#include "gpu/DrawingManager.h"
#include "gpu/ProxyProvider.h"
#ifdef TGFX_D3D12_TEST_HOOKS
#include "gpu/d3d12/D3D12GPU.h"
#include "tgfx/gpu/d3d12/D3D12Device.h"
#endif
#include "gpu/processors/ConstColorProcessor.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/proxies/GPUShapeProxy.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/proxies/TextureRenderTargetProxy.h"
#include "gpu/proxies/VertexBufferView.h"
#include "gpu/tasks/AtlasUploadTask.h"
#include "gpu/tasks/RuntimeDrawTask.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/SurfaceReadback.h"
#include "tgfx/gpu/CommandBuffer.h"
#include "tgfx/gpu/CommandEncoder.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/gpu/GPUBuffer.h"
#include "tgfx/gpu/RenderPass.h"
#include "tgfx/gpu/RuntimeEffect.h"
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

TGFX_TEST(RecordingTest, ResourceAllocationFailureIsLocal) {
  class FailingTarget final : public TextureRenderTargetProxy {
   public:
    FailingTarget(Context* context, int* attempts)
        : TextureRenderTargetProxy(8, 8, PixelFormat::RGBA_8888, 1), attempts(attempts) {
      this->context = context;
    }

   private:
    std::shared_ptr<TextureView> onMakeTexture(Context*) const override {
      ++*attempts;
      return nullptr;
    }

    int* attempts;
  };

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  for (bool retainTarget : {false, true}) {
    SCOPED_TRACE(retainTarget);
    int attempts = 0;
    auto failing = std::make_shared<FailingTarget>(context, &attempts);
    context->drawingManager()->addOpsRenderTask(failing, {}, PMColor::Red());
    if (!retainTarget) {
      failing.reset();
    }
    // A later temporary can retry the same pending allocation after the first draw fails.
    auto next = RenderTargetProxy::Make(context, 8, 8, false);
    ASSERT_NE(next, nullptr);
    context->drawingManager()->addOpsRenderTask(next, {}, PMColor::Blue());
    auto surface = Surface::Make(context, 8, 8);
    ASSERT_NE(surface, nullptr);
    surface->getCanvas()->drawImage(TextureImage::Wrap(next->asTextureProxy(), nullptr));
    next.reset();

    auto recording = context->flush();
    ASSERT_NE(recording, nullptr);
    EXPECT_TRUE(context->submit(std::move(recording), true));
    // Only the draw task should attempt allocation, even for a shareable target.
    EXPECT_EQ(attempts, 1);
    EXPECT_EQ(surface->getColor(0, 0), PMColor::Blue());
  }
}

TGFX_TEST(RecordingTest, ReuseDisjointTemporaryRenderTargets) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto manager = context->drawingManager();
  auto targetA = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetA != nullptr);
  std::weak_ptr<RenderTargetProxy> weakA = targetA;
  manager->addOpsRenderTask(targetA, {}, PMColor::Red());
  auto targetB = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetB != nullptr);
  std::weak_ptr<RenderTargetProxy> weakB = targetB;
  auto blue =
      ConstColorProcessor::Make(context->drawingAllocator(), PMColor::Blue(), InputMode::Ignore);
  ASSERT_TRUE(manager->fillRTWithFP(targetB, std::move(blue), 0));

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  // A reference released between flush and preparation should not pin the backing storage.
  ASSERT_FALSE(targetA->asTextureProxy()->getScratchKey().empty());
  ASSERT_FALSE(targetB->asTextureProxy()->getScratchKey().empty());
  targetA.reset();
  targetB.reset();
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto lockedA = weakA.lock();
  auto lockedB = weakB.lock();
  ASSERT_TRUE(lockedA != nullptr && lockedB != nullptr);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
#ifdef TGFX_TEST_ACCESS_PRIVATE
  std::weak_ptr pending = lockedA->asTextureProxy()->pendingAllocation;
  ASSERT_FALSE(pending.expired());
  EXPECT_EQ(pending.lock(), lockedB->asTextureProxy()->pendingAllocation);
  EXPECT_EQ(pending.lock()->resource, nullptr);
#endif
  EXPECT_TRUE(lockedA->asTextureProxy()->getScratchKey().empty());
  EXPECT_TRUE(lockedB->asTextureProxy()->getScratchKey().empty());
  ASSERT_NE(lockedA->getTextureView(), nullptr);
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_EQ(lockedA->asTextureProxy()->pendingAllocation, nullptr);
  EXPECT_FALSE(pending.expired());
#endif
  EXPECT_EQ(lockedA->getTextureView().get(), lockedB->getTextureView().get());
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_TRUE(pending.expired());
#endif
  EXPECT_EQ(lockedA->getRenderTarget().get(), lockedB->getRenderTarget().get());
}

TGFX_TEST(RecordingTest, ReuseDisjointMSAATemporaryRenderTargets) {
  // Observe the actual attachments without retaining the proxies during preparation.
  class ObservedTarget final : public TextureRenderTargetProxy {
   public:
    ObservedTarget(Context* context, int sampleCount, std::shared_ptr<RenderTarget>* observed)
        : TextureRenderTargetProxy(8, 8, PixelFormat::RGBA_8888, sampleCount), observed(observed) {
      this->context = context;
    }

    std::shared_ptr<RenderTarget> getRenderTarget() const override {
      auto target = TextureRenderTargetProxy::getRenderTarget();
      *observed = target;
      return target;
    }

   private:
    std::shared_ptr<RenderTarget>* observed;
  };

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto sampleCount = context->gpu()->getSampleCount(4, PixelFormat::RGBA_8888);
  if (sampleCount <= 1) {
    GTEST_SKIP() << "4x MSAA is not supported.";
  }
  auto surface = Surface::Make(context, 16, 8);
  ASSERT_NE(surface, nullptr);
  auto manager = context->drawingManager();
  auto drawAndCopy = [&](PMColor color, std::shared_ptr<RenderTarget>* observed) {
    auto target = std::make_shared<ObservedTarget>(context, sampleCount, observed);
    auto copy = context->proxyProvider()->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
    manager->addOpsRenderTask(target, {}, color);
    manager->addRenderTargetCopyTask(std::move(target), copy);
    return copy;
  };
  std::shared_ptr<RenderTarget> observedA = nullptr;
  std::shared_ptr<RenderTarget> observedB = nullptr;
  auto copyA = drawAndCopy(PMColor::Red(), &observedA);
  auto copyB = drawAndCopy(PMColor::Blue(), &observedB);
  surface->getCanvas()->drawImage(TextureImage::Wrap(copyA, nullptr));
  surface->getCanvas()->drawImage(TextureImage::Wrap(copyB, nullptr), 8, 0);
  ASSERT_TRUE(context->flushAndSubmit(true));

  ASSERT_NE(observedA, nullptr);
  ASSERT_NE(observedB, nullptr);
  auto renderTexture = observedA->getRenderTexture();
  auto resolveTexture = observedA->getSampleTexture();
  ASSERT_NE(renderTexture, nullptr);
  ASSERT_NE(resolveTexture, nullptr);
  EXPECT_EQ(observedB->getRenderTexture(), renderTexture);
  EXPECT_EQ(observedB->getSampleTexture(), resolveTexture);
  EXPECT_EQ(renderTexture->sampleCount(), sampleCount);
  EXPECT_EQ(resolveTexture->sampleCount(), 1);
  EXPECT_EQ(surface->getColor(4, 4), PMColor::Red());
  EXPECT_EQ(surface->getColor(12, 4), PMColor::Blue());
}

TGFX_TEST(RecordingTest, KeepOverlappingTemporaryRenderTargetsSeparate) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto manager = context->drawingManager();
  auto targetA = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetA != nullptr);
  std::weak_ptr<RenderTargetProxy> weakA = targetA;
  manager->addOpsRenderTask(targetA, {}, PMColor::Red());
  auto targetB = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetB != nullptr);
  std::weak_ptr<RenderTargetProxy> weakB = targetB;
  manager->addRenderTargetCopyTask(targetA, targetB->asTextureProxy());
  targetA = nullptr;
  targetB = nullptr;

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto lockedA = weakA.lock();
  auto lockedB = weakB.lock();
  ASSERT_TRUE(lockedA != nullptr && lockedB != nullptr);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
  EXPECT_NE(lockedA->getTextureView().get(), lockedB->getTextureView().get());
  EXPECT_NE(lockedA->getRenderTarget().get(), lockedB->getRenderTarget().get());
}

TGFX_TEST(RecordingTest, ExternallyHeldTemporaryRenderTargetNotReused) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto manager = context->drawingManager();
  auto heldA = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(heldA != nullptr);
  manager->addOpsRenderTask(heldA, {}, PMColor::Red());
  auto targetB = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetB != nullptr);
  std::weak_ptr<RenderTargetProxy> weakB = targetB;
  manager->addOpsRenderTask(std::move(targetB), {}, PMColor::Blue());

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto lockedB = weakB.lock();
  ASSERT_TRUE(lockedB != nullptr);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
  // Externally held proxies stay unbound until first use.
  EXPECT_FALSE(heldA->asTextureProxy()->getScratchKey().empty());
  EXPECT_TRUE(lockedB->asTextureProxy()->getScratchKey().empty());
  EXPECT_NE(heldA->getTextureView().get(), lockedB->getTextureView().get());
  EXPECT_NE(heldA->getRenderTarget().get(), lockedB->getRenderTarget().get());
}

TGFX_TEST(RecordingTest, TemporaryRenderTargetsRetainedAfterFlush) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto first = RenderTargetProxy::Make(context, 8, 8, false);
  auto second = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(first && second);
  std::weak_ptr<RenderTargetProxy> weakFirst = first;
  std::weak_ptr<RenderTargetProxy> weakSecond = second;
  manager->addOpsRenderTask(std::move(first), {}, PMColor::Red());
  manager->addOpsRenderTask(std::move(second), {}, PMColor::Blue());

  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);
  first = weakFirst.lock();
  second = weakSecond.lock();
  ASSERT_TRUE(first && second);
  ASSERT_TRUE(context->submit(std::move(recording), true));
  ASSERT_NE(first->getRenderTarget(), nullptr);
  ASSERT_NE(second->getRenderTarget(), nullptr);
  EXPECT_NE(first->getRenderTarget().get(), second->getRenderTarget().get());
}

TGFX_TEST(RecordingTest, CopyTextureReuseEligibility) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto source = RenderTargetProxy::Make(context, 32, 32, false);
  ASSERT_NE(source, nullptr);
  manager->addOpsRenderTask(source, {}, PMColor::Red());

  // All copies have 16x16 backing storage, including the padded 9x9 destination.
  auto addCopy = [&](int size, int offset, const UniqueKey& key = {}) {
    auto copy = context->proxyProvider()->createTextureProxy(
        key, size, size, PixelFormat::RGBA_8888, false, ImageOrigin::TopLeft, BackingFit::Approx);
    manager->addRenderTargetCopyTask(source, copy, offset, offset);
    return copy;
  };
  auto held = addCopy(16, 0);
  auto key = UniqueKey::Make();
  std::weak_ptr<TextureProxy> cached = addCopy(16, 0, key);
  std::weak_ptr<TextureProxy> partial = addCopy(9, 23);
  auto target = RenderTargetProxy::Make(context, 16, 16, false);
  std::weak_ptr<RenderTargetProxy> attachment = target;
  manager->addOpsRenderTask(std::move(target), {}, PMColor::Blue());
  std::weak_ptr<TextureProxy> first = addCopy(16, 16);
  std::weak_ptr<TextureProxy> second = addCopy(16, 4);

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto keyed = cached.lock();
  auto padded = partial.lock();
  auto rt = attachment.lock();
  auto a = first.lock();
  auto b = second.lock();
  ASSERT_TRUE(held && keyed && padded && rt && a && b);
  ASSERT_EQ(padded->backingStoreWidth(), 16);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
  auto view = a->getTextureView();
  ASSERT_NE(view, nullptr);
  EXPECT_EQ(view.get(), b->getTextureView().get());
  EXPECT_NE(view.get(), held->getTextureView().get());
  EXPECT_NE(view.get(), keyed->getTextureView().get());
  EXPECT_EQ(view.get(), padded->getTextureView().get());
  EXPECT_NE(view.get(), rt->getTextureView().get());
}

namespace {
enum class RetainedTexture { Input, Output };

class RetainingEffect final : public RuntimeEffect {
 public:
  explicit RetainingEffect(RetainedTexture which) : which(which) {
  }

  bool onDraw(CommandEncoder* encoder, const std::vector<std::shared_ptr<Texture>>& inputs,
              std::shared_ptr<Texture> output, const Point&) const override {
    if (!saved) {
      saved = which == RetainedTexture::Input ? inputs.front() : output;
      auto pass = encoder->beginRenderPass(
          RenderPassDescriptor(output, LoadAction::Clear, StoreAction::Store, PMColor::Red()));
      if (!pass) {
        return false;
      }
      pass->end();
    } else {
      encoder->copyTextureToTexture(saved, Rect::MakeWH(16, 16), output, Point::Zero());
    }
    return true;
  }

 private:
  RetainedTexture which;
  mutable std::shared_ptr<Texture> saved = nullptr;
};

void CheckRetainedTexture(RetainedTexture which, ImageOrigin inputOrigin = ImageOrigin::TopLeft,
                          bool acrossSubmissions = false) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto makeTarget = [&] { return RenderTargetProxy::Make(context, 16, 16, false); };
  auto input = RenderTargetProxy::Make(context, 16, 16, false, 1, false, inputOrigin);
  auto output = makeTarget();
  auto blue = makeTarget();
  auto result = makeTarget();
  ASSERT_TRUE(input && output && blue && result);
  auto effect = std::make_shared<RetainingEffect>(which);
  manager->addOpsRenderTask(input, {}, PMColor::Red());
  manager->addRuntimeDrawTask(output, {{input->asTextureProxy(), nullptr}}, effect, Point::Zero());

  // Only the retained texture's proxy is eligible to supply storage to the blue draw.
  auto other = which == RetainedTexture::Input ? output : input;
  input.reset();
  output.reset();
  if (acrossSubmissions) {
    // Release the first batch's proxies before the cache looks for a matching blue target.
    ASSERT_TRUE(context->flushAndSubmit(true));
  }
  manager->addOpsRenderTask(std::move(blue), {}, PMColor::Blue());
  manager->addRuntimeDrawTask(result, {{other->asTextureProxy(), nullptr}}, effect, Point::Zero());

  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->drawImage(TextureImage::Wrap(result->asTextureProxy(), nullptr));
  ASSERT_TRUE(context->flushAndSubmit(true));
  EXPECT_EQ(surface->getColor(0, 0), PMColor::Red());
}
}  // namespace

TGFX_TEST(RecordingTest, RetainRuntimeInput) {
  CheckRetainedTexture(RetainedTexture::Input);
}

TGFX_TEST(RecordingTest, RetainRuntimeConvertedInput) {
  // A bottom-left input requires a temporary top-left texture during encoding.
  CheckRetainedTexture(RetainedTexture::Input, ImageOrigin::BottomLeft);
}

TGFX_TEST(RecordingTest, RetainRuntimeOutput) {
  CheckRetainedTexture(RetainedTexture::Output);
}

TGFX_TEST(RecordingTest, RetainRuntimeInputAcrossSubmissions) {
  CheckRetainedTexture(RetainedTexture::Input, ImageOrigin::TopLeft, true);
}

TGFX_TEST(RecordingTest, RetainRuntimeOutputAcrossSubmissions) {
  CheckRetainedTexture(RetainedTexture::Output, ImageOrigin::TopLeft, true);
}

TGFX_TEST(RecordingTest, ResourceOriginIsolation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto source = RenderTargetProxy::Make(context, 32, 32, false);
  ASSERT_NE(source, nullptr);
  manager->addOpsRenderTask(source, {}, PMColor::Red());
  auto addCopy = [&](ImageOrigin origin) -> std::weak_ptr<TextureProxy> {
    auto dest = context->proxyProvider()->createTextureProxy({}, 16, 16, PixelFormat::RGBA_8888,
                                                             false, origin);
    manager->addRenderTargetCopyTask(source, dest, 0, 0);
    return dest;
  };
  auto first = addCopy(ImageOrigin::TopLeft);
  auto middle = addCopy(ImageOrigin::BottomLeft);
  auto last = addCopy(ImageOrigin::TopLeft);
  ASSERT_FALSE(first.expired() || middle.expired() || last.expired());
  // Origin can change on a cache hit, but proxies sharing a live view must agree on it.
  auto key = first.lock()->getScratchKey();
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, middle.lock()->getScratchKey());
  EXPECT_EQ(key, last.lock()->getScratchKey());

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto a = first.lock();
  auto b = middle.lock();
  auto c = last.lock();
  ASSERT_TRUE(a && b && c);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
  auto top = a->getTextureView();
  auto bottom = b->getTextureView();
  ASSERT_TRUE(top && bottom);
  EXPECT_EQ(top, c->getTextureView());
  EXPECT_NE(top, bottom);
  EXPECT_EQ(top->origin(), ImageOrigin::TopLeft);
  EXPECT_EQ(bottom->origin(), ImageOrigin::BottomLeft);
}

TGFX_TEST(RecordingTest, ResourceScratchKeyCompatibility) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto provider = context->proxyProvider();
  auto texture = provider->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  auto compatible = provider->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  auto mipmapped = provider->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888, true);
  auto target = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(texture && compatible && mipmapped && target);
  auto key = texture->getScratchKey();
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, compatible->getScratchKey());
  EXPECT_NE(key, mipmapped->getScratchKey());
  EXPECT_NE(key, target->asTextureProxy()->getScratchKey());
  texture->assignUniqueKey(UniqueKey::Make());
  EXPECT_TRUE(texture->getScratchKey().empty());
  auto readback = provider->createReadbackBufferProxy();
  ASSERT_NE(readback, nullptr);
  EXPECT_TRUE(readback->getScratchKey().empty());
#ifdef TGFX_TEST_ACCESS_PRIVATE
  auto targetKey = target->asTextureProxy()->getScratchKey();
  auto textureView = compatible->getTextureView();
  auto targetView = target->getTextureView();
  ASSERT_TRUE(textureView && targetView);
  EXPECT_EQ(key, textureView->scratchKey);
  EXPECT_EQ(targetKey, targetView->scratchKey);
#endif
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

TGFX_TEST(RecordingTest, SameTaskRepeatedResourceNotReused) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto first = RenderTargetProxy::Make(context, 8, 8, false);
  auto repeated = RenderTargetProxy::Make(context, 8, 8, false);
  auto control = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(first && repeated && control);
  std::weak_ptr<RenderTargetProxy> weakFirst = first;
  std::weak_ptr<RenderTargetProxy> weakRepeated = repeated;
  std::weak_ptr<RenderTargetProxy> weakControl = control;
  manager->addOpsRenderTask(std::move(first), {}, PMColor::Red());
  // Use the same proxy as input and output for planning only. Never encode the feedback loop.
  auto effect = TextureEffect::Make(context->drawingAllocator(), repeated->asTextureProxy());
  ASSERT_TRUE(manager->fillRTWithFP(std::move(repeated), std::move(effect), 0));
  manager->addOpsRenderTask(std::move(control), {}, PMColor::Blue());

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  first = weakFirst.lock();
  repeated = weakRepeated.lock();
  control = weakControl.lock();
  ASSERT_TRUE(first && repeated && control);
  auto view = first->getTextureView();
  ASSERT_NE(view, nullptr);
  ASSERT_NE(repeated->getTextureView(), nullptr);
  EXPECT_NE(repeated->getTextureView(), view);
  EXPECT_EQ(control->getTextureView(), view);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
}

// These tests inspect the current drawing buffer. MSVC lacks clang's -fno-access-control.
#ifdef TGFX_TEST_ACCESS_PRIVATE
TGFX_TEST(RecordingTest, ResourcePreparationUsesFinalTaskOrder) {
  class SampleTask final : public RenderTask {
   public:
    using RenderTask::RenderTask;
    std::shared_ptr<TextureProxy> input = nullptr;
    int prepareCount = 0;

    void prepare(ResourceAllocator* resources) override {
      ++prepareCount;
      resources->acquire(input);
    }

    void execute(CommandEncoder*) override {
    }
  };

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto current = manager->getDrawingBuffer();
  auto allocator = &current->drawingAllocator;
  auto last = allocator->make<SampleTask>(allocator);
  auto discarded = RenderTargetProxy::Make(context, 8, 8, false);
  auto first = RenderTargetProxy::Make(context, 8, 8, false);
  auto middle = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(discarded && first && middle);
  last->input = discarded->asTextureProxy();
  std::weak_ptr<RenderTargetProxy> weakDiscarded = discarded;
  discarded.reset();
  manager->addOpsRenderTask(first, {}, PMColor::Red());
  manager->addOpsRenderTask(middle, {}, PMColor::Blue());
  // The consumer was constructed first and retargeted before the batch was sealed.
  last->input = first->asTextureProxy();
  EXPECT_TRUE(weakDiscarded.expired());
  auto consumer = last.get();
  current->renderTasks.emplace_back(std::move(last));
  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  EXPECT_EQ(consumer->prepareCount, 0);
  ResourceAllocator resources;
  buffer->prepareResources(&resources);
  EXPECT_EQ(consumer->prepareCount, 1);
  EXPECT_EQ(consumer->input, first->asTextureProxy());
  EXPECT_FALSE(first->asTextureProxy()->getScratchKey().empty());
  const auto& intervals = resources.intervals;
  ASSERT_EQ(intervals.size(), 2u);
  EXPECT_EQ(intervals[0].proxy.lock(), first->asTextureProxy());
  EXPECT_EQ(intervals[0].start, 0u);
  EXPECT_EQ(intervals[0].end, 2u);
  EXPECT_EQ(intervals[0].references, 2);
  EXPECT_EQ(intervals[1].proxy.lock(), middle->asTextureProxy());
  EXPECT_EQ(intervals[1].start, 1u);
  EXPECT_EQ(intervals[1].end, 1u);
  resources.assign();
  EXPECT_EQ(consumer->input->getTextureView(), first->getTextureView());
  EXPECT_NE(consumer->input->getTextureView(), nullptr);
}

namespace {
enum class SharedShapeHolder { None, Texture, ShapeProxy, RetainAfterFlush, ReleaseBeforeSubmit };

class ShapeRequestTask final : public RenderTask {
 public:
  using RenderTask::RenderTask;
  std::shared_ptr<GPUShapeProxy> shapeProxy = nullptr;

  void prepare(ResourceAllocator* resources) override {
    resources->acquire(shapeProxy);
  }

  void execute(CommandEncoder*) override {
  }
};

void CheckSharedShapeProxyReuse(SharedShapeHolder holder) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto current = manager->getDrawingBuffer();
  auto allocator = &current->drawingAllocator;

  auto previous = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(previous, nullptr);
  std::weak_ptr<TextureProxy> weakPrevious = previous->asTextureProxy();
  manager->addOpsRenderTask(std::move(previous), {}, PMColor::Red());

  auto target = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(target, nullptr);
  auto texture = target->asTextureProxy();
  ASSERT_NE(texture, nullptr);
  target.reset();
  auto shapeProxy = std::make_shared<GPUShapeProxy>(Matrix::I(), nullptr, texture);
  std::weak_ptr<TextureProxy> weakTexture = texture;
  auto first = allocator->make<ShapeRequestTask>(allocator);
  auto second = allocator->make<ShapeRequestTask>(allocator);
  first->shapeProxy = shapeProxy;
  second->shapeProxy = shapeProxy;
  current->renderTasks.emplace_back(std::move(first));
  current->renderTasks.emplace_back(std::move(second));
  std::weak_ptr<GPUShapeProxy> weakShape = shapeProxy;
  if (holder != SharedShapeHolder::Texture) {
    texture.reset();
  }
  if (holder != SharedShapeHolder::ShapeProxy && holder != SharedShapeHolder::ReleaseBeforeSubmit) {
    shapeProxy.reset();
  }

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  if (holder == SharedShapeHolder::RetainAfterFlush) {
    shapeProxy = weakShape.lock();
    ASSERT_NE(shapeProxy, nullptr);
  } else if (holder == SharedShapeHolder::ReleaseBeforeSubmit) {
    shapeProxy.reset();
  }
  ResourceAllocator resources;
  buffer->prepareResources(&resources);
  const auto& intervals = resources.intervals;
  ASSERT_EQ(intervals.size(), 2u);
  EXPECT_EQ(intervals[0].start, 0u);
  EXPECT_EQ(intervals[0].end, 0u);
  EXPECT_EQ(intervals[0].references, 1);
  EXPECT_EQ(intervals[1].start, 1u);
  EXPECT_EQ(intervals[1].end, 2u);
  EXPECT_EQ(intervals[1].references, 1);
  resources.assign();
  auto lockedPrevious = weakPrevious.lock();
  auto lockedTexture = weakTexture.lock();
  ASSERT_TRUE(lockedPrevious != nullptr);
  ASSERT_TRUE(lockedTexture != nullptr);
  buffer->reset();
  auto previousView = lockedPrevious->getTextureView();
  auto textureView = lockedTexture->getTextureView();
  ASSERT_NE(previousView, nullptr);
  ASSERT_NE(textureView, nullptr);
  if (holder == SharedShapeHolder::None || holder == SharedShapeHolder::ReleaseBeforeSubmit) {
    EXPECT_EQ(textureView.get(), previousView.get());
  } else {
    EXPECT_NE(textureView.get(), previousView.get());
  }
}
}  // namespace

TGFX_TEST(RecordingTest, SharedShapeProxyLifetimeAndReuse) {
  CheckSharedShapeProxyReuse(SharedShapeHolder::None);
  CheckSharedShapeProxyReuse(SharedShapeHolder::Texture);
  CheckSharedShapeProxyReuse(SharedShapeHolder::ShapeProxy);
  CheckSharedShapeProxyReuse(SharedShapeHolder::RetainAfterFlush);
  CheckSharedShapeProxyReuse(SharedShapeHolder::ReleaseBeforeSubmit);
}

TGFX_TEST(RecordingTest, ResourceTimeline) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto drawingBuffer = manager->getDrawingBuffer();
  ASSERT_NE(drawingBuffer, nullptr);

  auto atlasTexture =
      context->proxyProvider()->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  ASSERT_NE(atlasTexture, nullptr);
  auto atlasTask = AtlasUploadTask::Make(&drawingBuffer->drawingAllocator, atlasTexture);
  ASSERT_NE(atlasTask, nullptr);
  drawingBuffer->atlasTasks.emplace_back(std::move(atlasTask));

  auto renderTarget = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(renderTarget, nullptr);
  auto surface = Surface::MakeFrom(renderTarget, 0, false);
  ASSERT_NE(surface, nullptr);
  auto atlasEffect = TextureEffect::Make(&drawingBuffer->drawingAllocator, atlasTexture);
  ASSERT_TRUE(manager->fillRTWithFP(renderTarget, std::move(atlasEffect), 0));
  auto readback = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_NE(readback, nullptr);
  auto readbackBuffer = readback->proxy;
  auto vertexBuffer = context->proxyProvider()->sharedVertexBuffer;
  ASSERT_NE(readbackBuffer, nullptr);
  ASSERT_NE(vertexBuffer, nullptr);

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  ResourceAllocator resources;
  buffer->prepareResources(&resources);
  EXPECT_EQ(resources.firstRenderTaskIndex, 2u);
  ASSERT_EQ(resources.intervals.size(), 4u);

  const auto& upload = resources.intervals[0];
  EXPECT_EQ(upload.proxy.lock().get(), vertexBuffer.get());
  EXPECT_EQ(upload.start, 0u);
  EXPECT_EQ(upload.end, 2u);
  EXPECT_EQ(upload.references, 2);
  EXPECT_FALSE(upload.multipleFirstUses);

  const auto& atlas = resources.intervals[1];
  EXPECT_EQ(atlas.proxy.lock().get(), atlasTexture.get());
  EXPECT_EQ(atlas.start, 1u);
  EXPECT_EQ(atlas.end, 2u);
  EXPECT_EQ(atlas.references, 2);
  EXPECT_FALSE(atlas.multipleFirstUses);

  const auto& target = resources.intervals[2];
  EXPECT_EQ(target.proxy.lock().get(), renderTarget->asTextureProxy().get());
  EXPECT_EQ(target.start, 2u);
  EXPECT_EQ(target.end, 3u);
  EXPECT_EQ(target.references, 2);
  EXPECT_FALSE(target.multipleFirstUses);

  const auto& readbackInterval = resources.intervals[3];
  EXPECT_EQ(readbackInterval.proxy.lock().get(), readbackBuffer.get());
  EXPECT_EQ(readbackInterval.start, 3u);
  EXPECT_EQ(readbackInterval.end, 3u);
  EXPECT_EQ(readbackInterval.references, 1);
  EXPECT_FALSE(readbackInterval.multipleFirstUses);
}

TGFX_TEST(RecordingTest, ResourceTimelineSkipsBufferOwnerTracking) {
  struct RequestTask final {
    std::shared_ptr<VertexBufferView> view = nullptr;

    void prepare(ResourceAllocator* resources) {
      resources->acquire(view);
    }
  };
  auto proxy = std::shared_ptr<GPUBufferProxy>(new GPUBufferProxy());
  auto view = std::make_shared<VertexBufferView>(proxy, 0, 16);
  RequestTask first;
  RequestTask last;
  first.view = view;
  last.view = view;

  ResourceAllocator resources;
  resources.prepareTask(&first);
  resources.prepareTask(&last);
  EXPECT_TRUE(resources.members.empty());
  ASSERT_EQ(resources.intervals.size(), 1u);
  const auto& interval = resources.intervals.front();
  EXPECT_EQ(interval.proxy.lock(), proxy);
  EXPECT_EQ(interval.start, 0u);
  EXPECT_EQ(interval.end, 1u);
  EXPECT_TRUE(interval.mayEscape);
}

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

  auto encode = [&](std::shared_ptr<CommandEncoder> encoder) {
    ResourceAllocator resources;
    drawingBuffer->prepareResources(&resources);
    resources.assign();
    return drawingBuffer->encode(std::move(encoder));
  };
  auto failedCommandBuffer = encode(std::make_shared<TestCommandEncoder>(context->gpu(), false));
  EXPECT_EQ(failedCommandBuffer, nullptr);
  drawingBuffer->completeSubmission(false);
  drawingBuffer->reset();
  EXPECT_EQ(readback->status(context), ReadbackStatus::Failed);
  EXPECT_EQ(readback->getGPUBuffer(context), nullptr);

  auto published = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(published != nullptr);
  drawingBuffer = context->drawingManager()->currentBuffer;
  ASSERT_TRUE(drawingBuffer != nullptr);
  auto commandBuffer = encode(std::make_shared<TestCommandEncoder>(context->gpu(), true));
  ASSERT_TRUE(commandBuffer != nullptr);
  drawingBuffer->completeSubmission(true);
  EXPECT_TRUE(published->getGPUBuffer(context) != nullptr);
  drawingBuffer->reset();

  auto copyFailed = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(copyFailed != nullptr);
  drawingBuffer = context->drawingManager()->currentBuffer;
  ASSERT_TRUE(drawingBuffer != nullptr);
  commandBuffer = encode(std::make_shared<TestCommandEncoder>(context->gpu(), true, false));
  ASSERT_TRUE(commandBuffer != nullptr);
  drawingBuffer->completeSubmission(true);
  drawingBuffer->reset();
  EXPECT_EQ(copyFailed->status(context), ReadbackStatus::Failed);
  EXPECT_EQ(copyFailed->getGPUBuffer(context), nullptr);

  auto rejected = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(rejected != nullptr);
  drawingBuffer = context->drawingManager()->currentBuffer;
  ASSERT_TRUE(drawingBuffer != nullptr);
  commandBuffer = encode(std::make_shared<TestCommandEncoder>(context->gpu(), true));
  ASSERT_TRUE(commandBuffer != nullptr);
  drawingBuffer->completeSubmission(false);
  drawingBuffer->reset();
  EXPECT_EQ(rejected->status(context), ReadbackStatus::Failed);
  EXPECT_EQ(rejected->getGPUBuffer(context), nullptr);
}

namespace {
class ForwardingRenderTargetProxy final : public RenderTargetProxy {
 public:
  explicit ForwardingRenderTargetProxy(std::shared_ptr<RenderTargetProxy> target)
      : target(std::move(target)) {
  }

  Context* getContext() const override {
    return target->getContext();
  }

  int width() const override {
    return target->width();
  }

  int height() const override {
    return target->height();
  }

  PixelFormat format() const override {
    return target->format();
  }

  int sampleCount() const override {
    return target->sampleCount();
  }

  ImageOrigin origin() const override {
    return target->origin();
  }

  bool externallyOwned() const override {
    return target->externallyOwned();
  }

  std::shared_ptr<TextureProxy> asTextureProxy() const override {
    return target->asTextureProxy();
  }

  std::shared_ptr<TextureView> getTextureView() const override {
    return target->getTextureView();
  }

  std::shared_ptr<RenderTarget> getRenderTarget() const override {
    return target->getRenderTarget();
  }

 private:
  std::shared_ptr<RenderTargetProxy> target;
};

struct TargetRequestTask final {
  std::shared_ptr<RenderTargetProxy> input = nullptr;

  void prepare(ResourceAllocator* resources) {
    resources->acquire(input);
  }
};
}  // namespace

TGFX_TEST(RecordingTest, ResourcePreparationDistinguishesForwardedTargets) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto targetA = RenderTargetProxy::Make(context, 8, 8, false);
  auto targetB = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetA && targetB);
  auto textureA = targetA->asTextureProxy();
  auto textureB = targetB->asTextureProxy();
  ASSERT_TRUE(textureA && textureB);
  ASSERT_NE(textureA.get(), textureB.get());
  auto wrapperA = std::make_shared<ForwardingRenderTargetProxy>(targetA);
  auto wrapperB = std::make_shared<ForwardingRenderTargetProxy>(targetB);

  ResourceAllocator resources;
  // A and B forward different textures through the same call site.
  TargetRequestTask tasks[4];
  for (int i = 0; i < 4; ++i) {
    tasks[i].input = i % 2 == 0 ? wrapperA : wrapperB;
    resources.prepareTask(&tasks[i]);
  }

  ASSERT_EQ(resources.intervals.size(), 2u);
  EXPECT_EQ(resources.intervals[0].proxy.lock(), textureA);
  EXPECT_EQ(resources.intervals[0].start, 0u);
  EXPECT_EQ(resources.intervals[0].end, 2u);
  EXPECT_EQ(resources.intervals[0].references, 1);
  EXPECT_EQ(resources.intervals[1].proxy.lock(), textureB);
  EXPECT_EQ(resources.intervals[1].start, 1u);
  EXPECT_EQ(resources.intervals[1].end, 3u);
  EXPECT_EQ(resources.intervals[1].references, 1);
}
#endif

}  // namespace tgfx
