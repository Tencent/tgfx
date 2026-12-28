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

#include <Metal/Metal.h>
#include <QuartzCore/QuartzCore.h>
#include <cmath>
#include <memory>
#include "gpu/DrawingManager.h"
#include "gpu/RenderContext.h"
#include "gpu/metal/MetalCommandQueue.h"
#include "gpu/metal/MetalDrawableProxy.h"
#include "gpu/metal/MetalGPU.h"
#include "gpu/metal/MetalSemaphore.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/SurfaceReadback.h"
#include "tgfx/gpu/metal/MetalWindow.h"
#include "utils/TestUtils.h"

namespace tgfx {

static bool NearlyMatches(const uint8_t* pixel, const Color& expected) {
  return std::abs(pixel[0] - static_cast<int>(expected.red * 255)) <= 1 &&
         std::abs(pixel[1] - static_cast<int>(expected.green * 255)) <= 1 &&
         std::abs(pixel[2] - static_cast<int>(expected.blue * 255)) <= 1 &&
         std::abs(pixel[3] - static_cast<int>(expected.alpha * 255)) <= 1;
}

static bool ReadCenterPixel(Surface* surface, const Color& expected) {
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  uint8_t pixel[4] = {};
  if (!surface->readPixels(info, pixel, surface->width() / 2, surface->height() / 2)) {
    return false;
  }
  return NearlyMatches(pixel, expected);
}

static bool ReadbackMatches(Context* context, SurfaceReadback* readback, const Color& expected) {
  auto pixels = readback->lockPixels(context);
  if (pixels == nullptr) {
    return false;
  }
  auto bytes = static_cast<const uint8_t*>(pixels);
  uint8_t rgba[4] = {bytes[0], bytes[1], bytes[2], bytes[3]};
  if (readback->info().colorType() == ColorType::BGRA_8888) {
    rgba[0] = bytes[2];
    rgba[2] = bytes[0];
  }
  readback->unlockPixels(context);
  return NearlyMatches(rgba, expected);
}

static CAMetalLayer* MakeOwnedTestLayer(id<MTLDevice> device, int width, int height) {
  auto layer = [[CAMetalLayer alloc] init];
  layer.device = device;
  layer.drawableSize = CGSizeMake(width, height);
  // Reading back blits from the drawable texture, which requires sample/blit access.
  layer.framebufferOnly = NO;
  layer.maximumDrawableCount = 3;
  return layer;
}

static CAMetalLayer* MakeTestLayer(id<MTLDevice> device, int width, int height) {
  auto layer = MakeOwnedTestLayer(device, width, height);
  return [layer autorelease];
}

static MetalDrawableProxy* SurfaceProxy(Surface* surface) {
  return static_cast<MetalDrawableProxy*>(surface->renderContext->renderTarget.get());
}

/**
 * Verifies the synchronous readback of a window surface: reading back after drawing the frame
 * and before the batch is flushed returns the drawn content. readPixels() submits the batch,
 * which also presents the frame, so a second read without drawing again is rejected: there is
 * no unflushed batch drawing the frame that a readback copy could join.
 */
TGFX_TEST(MetalWindowTest, ReadPixelsInDrawingBatch) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  EXPECT_TRUE(window->supportsReadback());
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);

  auto yellow = Color::FromRGBA(255, 255, 0);
  surface->getCanvas()->clear(yellow);
  EXPECT_TRUE(ReadCenterPixel(surface.get(), yellow));
  // The read submitted and presented the frame.
  EXPECT_TRUE(SurfaceProxy(surface.get())->getMetalDrawable() == nil);
  EXPECT_FALSE(ReadCenterPixel(surface.get(), yellow));
}

/**
 * Verifies the asynchronous readback of a window surface: a readback recorded after drawing and
 * before the batch is flushed is copied in the same submission that presents the frame, after
 * the drawing recorded before it, and the independent SurfaceReadback stays valid after the
 * presentation.
 */
TGFX_TEST(MetalWindowTest, AsyncReadbackOutlivesPresentation) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);

  surface->getCanvas()->clear(Color::Blue());
  auto readback = surface->asyncReadPixels(Rect::MakeXYWH(8, 8, 1, 1));
  ASSERT_TRUE(readback != nullptr);
  context->flushAndSubmit(true);
  EXPECT_TRUE(SurfaceProxy(surface.get())->getMetalDrawable() == nil);
  EXPECT_TRUE(ReadbackMatches(context, readback.get(), Color::Blue()));
}

/**
 * Verifies that a window surface rejects readbacks once the batch that drew its frame has been
 * flushed, whether or not it has been submitted yet: a flushed batch is fixed, so no readback
 * copy can be added to it anymore, and a later batch would resolve a different frame. Drawing
 * again opens a new frame that is readable within its batch.
 */
TGFX_TEST(MetalWindowTest, ReadbackAfterFlushIsRejected) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);

  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);
  EXPECT_TRUE(surface->asyncReadPixels(Rect::MakeWH(1, 1)) == nullptr);
  context->submit(std::move(recording), true);
  EXPECT_TRUE(surface->asyncReadPixels(Rect::MakeWH(1, 1)) == nullptr);

  surface->getCanvas()->clear(Color::Green());
  EXPECT_TRUE(ReadCenterPixel(surface.get(), Color::Green()));
}

/**
 * Verifies that command buffer creation failure drops recordings without scheduling their
 * drawables or signaling a batch fence, and that a later recording can still render and read back.
 */
TGFX_TEST(MetalWindowTest, CommandEncoderCreationFailureDropsBatches) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto queue = static_cast<MetalCommandQueue*>(gpu->queue());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);
  ASSERT_TRUE(SurfaceProxy(surface.get())->getRenderTarget() != nullptr);

  surface->getCanvas()->clear(Color::Red());
  auto readback = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(readback != nullptr);
  auto first = context->flush();
  ASSERT_TRUE(first != nullptr);
  surface->getCanvas()->clear(Color::Blue());
  auto second = context->flush();
  ASSERT_TRUE(second != nullptr);
  surface->getCanvas()->clear(Color::Green());
  auto recoveryReadback = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_TRUE(recoveryReadback != nullptr);
  auto recovery = context->flush();
  ASSERT_TRUE(recovery != nullptr);

  auto nativeQueue = queue->commandQueue;
  queue->commandQueue = nil;
  context->submit(std::move(second), true);
  queue->commandQueue = nativeQueue;

  EXPECT_TRUE(queue->pendingDrawables.empty());
  EXPECT_TRUE(queue->pendingWaitSemaphores.empty());
  EXPECT_TRUE(queue->pendingSignalSemaphores.empty());
  EXPECT_TRUE(SurfaceProxy(surface.get())->getMetalDrawable() == nil);
  EXPECT_EQ(context->getDrawingBuffer(first.get()), nullptr);
  EXPECT_EQ(readback->status(context), ReadbackStatus::Failed);
  EXPECT_EQ(readback->getGPUBuffer(context), nullptr);

  context->submit(std::move(recovery), true);
  EXPECT_TRUE(ReadbackMatches(context, recoveryReadback.get(), Color::Green()));
  EXPECT_TRUE(SurfaceProxy(surface.get())->getMetalDrawable() == nil);
}

TGFX_TEST(MetalWindowTest, PendingSignalsAreDiscardedOnFailedSubmission) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto queue = static_cast<MetalCommandQueue*>(gpu->queue());
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);
  auto first = std::static_pointer_cast<MetalSemaphore>(queue->insertSemaphore());
  auto second = std::static_pointer_cast<MetalSemaphore>(queue->insertSemaphore());
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);

  auto nativeQueue = queue->commandQueue;
  queue->commandQueue = nil;
  EXPECT_FALSE(context->submit(std::move(recording), true));
  queue->commandQueue = nativeQueue;

  surface->getCanvas()->clear(Color::Blue());
  EXPECT_TRUE(context->flushAndSubmit(true));
  EXPECT_EQ(first->signalValue(), 0u);
  EXPECT_EQ(second->signalValue(), 0u);
  EXPECT_TRUE(queue->pendingSignalSemaphores.empty());
}

TGFX_TEST(MetalWindowTest, FailedSnapshotOnlyBatchDiscardsDrawable) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto queue = static_cast<MetalCommandQueue*>(gpu->queue());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);
  ASSERT_TRUE(context->flushAndSubmit(true));
  auto proxy = SurfaceProxy(surface.get());
  ASSERT_TRUE(proxy->getRenderTarget() != nullptr);
  auto snapshot = surface->makeImageSnapshot();
  ASSERT_TRUE(snapshot != nullptr);
  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);
  auto drawingBuffer = context->getDrawingBuffer(recording.get());
  ASSERT_TRUE(drawingBuffer != nullptr);
  EXPECT_TRUE(drawingBuffer->presentables.empty());
  ASSERT_EQ(drawingBuffer->windowUsages.size(), 1u);

  auto nativeQueue = queue->commandQueue;
  queue->commandQueue = nil;
  auto submitted = context->submit(std::move(recording));
  queue->commandQueue = nativeQueue;
  EXPECT_FALSE(submitted);
  EXPECT_TRUE(proxy->getMetalDrawable() == nil);
}

/**
 * Verifies that callers of flushAndSubmit() can detect a dropped batch and that the next
 * successful batch is reported normally.
 */
TGFX_TEST(MetalWindowTest, FlushAndSubmitReportsEncoderCreationFailure) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto queue = static_cast<MetalCommandQueue*>(context->gpu()->queue());
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear(Color::Red());

  auto nativeQueue = queue->commandQueue;
  queue->commandQueue = nil;
  auto submitted = context->flushAndSubmit(true);
  queue->commandQueue = nativeQueue;
  EXPECT_FALSE(submitted);

  surface->getCanvas()->clear(Color::Green());
  EXPECT_TRUE(context->flushAndSubmit(true));
  EXPECT_TRUE(ReadCenterPixel(surface.get(), Color::Green()));
}

/**
 * Verifies that the signal semaphore is exported only for the submitted target recording and is
 * not produced when the target batch is dropped.
 */
TGFX_TEST(MetalWindowTest, SignalSemaphoreFollowsTargetSubmission) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto queue = static_cast<MetalCommandQueue*>(context->gpu()->queue());
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_TRUE(surface != nullptr);

  surface->getCanvas()->clear(Color::Red());
  auto first = context->flush();
  ASSERT_TRUE(first != nullptr);
  surface->getCanvas()->clear(Color::Blue());
  auto second = context->flush();
  ASSERT_TRUE(second != nullptr);

  BackendSemaphore signal = {};
  ASSERT_TRUE(context->submit(std::move(second), true, &signal));
  MetalSyncInfo info = {};
  ASSERT_TRUE(signal.getMetalSync(&info));
  EXPECT_NE(info.event, nullptr);
  CFRelease(info.event);

  surface->getCanvas()->clear(Color::Green());
  auto dropped = context->flush();
  ASSERT_TRUE(dropped != nullptr);
  auto nativeQueue = queue->commandQueue;
  queue->commandQueue = nil;
  BackendSemaphore droppedSignal = {};
  EXPECT_FALSE(context->submit(std::move(dropped), true, &droppedSignal));
  queue->commandQueue = nativeQueue;
  EXPECT_FALSE(droppedSignal.isInitialized());
}

/**
 * Verifies that frames rotate through the layer's drawable pool without stalling: every batch
 * presents its frame and returns the drawable right away, so rendering more frames than the pool
 * holds never blocks, and every frame reads back its own content.
 */
TGFX_TEST(MetalWindowTest, FrameRotation) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);

  Color frameColors[] = {Color::Red(),   Color::Green(), Color::Blue(),
                         Color::White(), Color::Black(), Color::FromRGBA(255, 255, 0)};
  for (const auto& color : frameColors) {
    @autoreleasepool {
      surface->getCanvas()->clear(color);
      EXPECT_TRUE(ReadCenterPixel(surface.get(), color));
      EXPECT_TRUE(SurfaceProxy(surface.get())->getMetalDrawable() == nil);
    }
  }
}

/**
 * Verifies that a window without readback support (framebufferOnly = YES, the Metal default)
 * still renders and presents normally: only the readback itself is rejected.
 */
TGFX_TEST(MetalWindowTest, NonReadableWindowStillRenders) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto layer = [CAMetalLayer layer];
  layer.device = gpu->device();
  layer.drawableSize = CGSizeMake(16, 16);
  layer.framebufferOnly = YES;
  auto window = MetalWindow::MakeFrom(layer, nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  EXPECT_FALSE(window->supportsReadback());
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);

  surface->getCanvas()->clear(Color::Red());
  EXPECT_TRUE(surface->asyncReadPixels(Rect::MakeWH(1, 1)) == nullptr);
  auto recording = context->flush();
  EXPECT_TRUE(recording != nullptr);
  context->submit(std::move(recording), true);
  EXPECT_TRUE(SurfaceProxy(surface.get())->getMetalDrawable() == nil);
}

/**
 * Verifies that all surfaces of a window share one frame within a batch, that the frame is
 * presented once at the end of the batch, and that the surfaces' drawing applies to the frame in
 * the order it was recorded (A draws, B draws, A draws again), not in the order the surfaces'
 * drawing passes happen to be closed.
 */
TGFX_TEST(MetalWindowTest, SurfacesShareFrameWithinBatch) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);

  auto firstSurface = Surface::MakeFrom(context, window);
  auto secondSurface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(firstSurface != nullptr);
  ASSERT_TRUE(secondSurface != nullptr);
  EXPECT_EQ(SurfaceProxy(firstSurface.get()), SurfaceProxy(secondSurface.get()));
  firstSurface->getCanvas()->clear(Color::Red());
  secondSurface->getCanvas()->clear(Color::Blue());
  EXPECT_EQ(context->drawingManager()->currentBuffer->presentables.size(), 1u);
  // The later clear of the second surface wins.
  EXPECT_TRUE(ReadCenterPixel(firstSurface.get(), Color::Blue()));
  EXPECT_TRUE(SurfaceProxy(firstSurface.get())->getMetalDrawable() == nil);

  // A draws, B draws over part of it, A draws again over a smaller part.
  auto surfaceA = Surface::MakeFrom(context, window);
  auto surfaceB = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surfaceA != nullptr);
  ASSERT_TRUE(surfaceB != nullptr);
  surfaceA->getCanvas()->clear(Color::Red());
  Paint paint = {};
  paint.setColor(Color::Blue());
  surfaceB->getCanvas()->drawRect(Rect::MakeWH(8, 16), paint);
  paint.setColor(Color::Green());
  surfaceA->getCanvas()->drawRect(Rect::MakeWH(4, 16), paint);
  EXPECT_EQ(context->drawingManager()->currentBuffer->presentables.size(), 1u);
  uint8_t row[16 * 4] = {};
  auto info = ImageInfo::Make(16, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  ASSERT_TRUE(surfaceB->readPixels(info, row, 0, 8));
  EXPECT_TRUE(NearlyMatches(row + 2 * 4, Color::Green()));
  EXPECT_TRUE(NearlyMatches(row + 6 * 4, Color::Blue()));
  EXPECT_TRUE(NearlyMatches(row + 12 * 4, Color::Red()));
}

/**
 * Verifies that a readback through one surface of a window captures the drawing every surface of
 * the window recorded on the shared frame before it, and nothing recorded after it.
 */
TGFX_TEST(MetalWindowTest, ReadbackCapturesSharedFrameInOrder) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto surfaceA = Surface::MakeFrom(context, window);
  auto surfaceB = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surfaceA != nullptr);
  ASSERT_TRUE(surfaceB != nullptr);

  auto rect = Rect::MakeXYWH(8, 8, 1, 1);
  surfaceA->getCanvas()->clear(Color::Red());
  surfaceB->getCanvas()->clear(Color::Blue());
  auto first = surfaceA->asyncReadPixels(rect);
  ASSERT_TRUE(first != nullptr);
  surfaceA->getCanvas()->clear(Color::Green());
  auto second = surfaceB->asyncReadPixels(rect);
  ASSERT_TRUE(second != nullptr);
  surfaceB->getCanvas()->clear(Color::White());
  context->flushAndSubmit(true);
  EXPECT_TRUE(ReadbackMatches(context, first.get(), Color::Blue()));
  EXPECT_TRUE(ReadbackMatches(context, second.get(), Color::Green()));
}

/**
 * Verifies that a surface kept across batches and a surface created in the current batch use
 * one frame of the window, in either creation order: the batch resolves and presents a single
 * target, and a surface created while the batch already uses the frame keeps its content.
 */
TGFX_TEST(MetalWindowTest, LongLivedAndNewSurfacesShareFrame) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto drawingManager = context->drawingManager();
  auto longLived = Surface::MakeFrom(context, window);
  ASSERT_TRUE(longLived != nullptr);
  longLived->getCanvas()->clear(Color::Red());
  context->flushAndSubmit(true);

  // The long-lived surface draws first, then a new surface joins its frame.
  longLived->getCanvas()->clear(Color::Green());
  auto joined = Surface::MakeFrom(context, window);
  ASSERT_TRUE(joined != nullptr);
  EXPECT_EQ(SurfaceProxy(joined.get()), SurfaceProxy(longLived.get()));
  EXPECT_TRUE(ReadCenterPixel(joined.get(), Color::Green()));
  EXPECT_TRUE(SurfaceProxy(longLived.get())->getMetalDrawable() == nil);

  // A new surface is created first, then the long-lived surface switches to its target.
  auto created = Surface::MakeFrom(context, window);
  ASSERT_TRUE(created != nullptr);
  created->getCanvas()->clear(Color::Blue());
  Paint paint = {};
  paint.setColor(Color::Green());
  longLived->getCanvas()->drawRect(Rect::MakeWH(4, 16), paint);
  EXPECT_EQ(SurfaceProxy(longLived.get()), SurfaceProxy(created.get()));
  EXPECT_EQ(drawingManager->currentBuffer->presentables.size(), 1u);
  uint8_t row[16 * 4] = {};
  auto info = ImageInfo::Make(16, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  ASSERT_TRUE(longLived->readPixels(info, row, 0, 8));
  EXPECT_TRUE(NearlyMatches(row + 2 * 4, Color::Green()));
  EXPECT_TRUE(NearlyMatches(row + 12 * 4, Color::Blue()));
  EXPECT_TRUE(SurfaceProxy(created.get())->getMetalDrawable() == nil);
}

/**
 * Verifies that once a surface of a different size is created for a resized window, the surfaces
 * created before it stop drawing into the window, so a batch never resolves two frames.
 */
TGFX_TEST(MetalWindowTest, StaleSurfaceIgnoredAfterResize) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto layer = MakeTestLayer(gpu->device(), 16, 16);
  auto window = MetalWindow::MakeFrom(layer, nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto staleSurface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(staleSurface != nullptr);
  staleSurface->getCanvas()->clear(Color::Red());
  context->flushAndSubmit(true);

  layer.drawableSize = CGSizeMake(32, 24);
  auto resized = Surface::MakeFrom(context, window);
  ASSERT_TRUE(resized != nullptr);
  EXPECT_EQ(resized->width(), 32);
  EXPECT_EQ(resized->height(), 24);
  resized->getCanvas()->clear(Color::Blue());
  auto staleProxy = SurfaceProxy(staleSurface.get());
  staleSurface->getCanvas()->clear(Color::Red());
  EXPECT_EQ(SurfaceProxy(staleSurface.get()), staleProxy);
  EXPECT_TRUE(staleSurface->asyncReadPixels(Rect::MakeWH(1, 1)) == nullptr);
  EXPECT_EQ(context->drawingManager()->currentBuffer->presentables.size(), 1u);
  EXPECT_TRUE(ReadCenterPixel(resized.get(), Color::Blue()));
}

/**
 * Verifies the frame-retention contract of flushed-but-unsubmitted work: the Recording keeps
 * the window alive, and dropping it releases the window while the buffered rendering commands
 * still run; Metal presents through the frame's proxy without the window. The proxies hold their
 * windows weakly, so this retention never forms a device reference cycle.
 */
TGFX_TEST(MetalWindowTest, DroppedRecordingReleasesWindow) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto window =
      MetalWindow::MakeFrom(MakeTestLayer(gpu->device(), 16, 16), nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);

  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);

  std::weak_ptr<Window> weakWindow = window;
  surface = nullptr;
  window = nullptr;
  EXPECT_FALSE(weakWindow.expired());
  recording = nullptr;
  EXPECT_TRUE(weakWindow.expired());
  auto offscreen = Surface::Make(context, 8, 8);
  ASSERT_TRUE(offscreen != nullptr);
  offscreen->getCanvas()->clear(Color::Black());
  context->flushAndSubmit(true);
}

/**
 * Verifies that a window whose host layer has already been destroyed stays safe to query and
 * refuses to create a new surface instead of touching the deallocated layer.
 */
TGFX_TEST(MetalWindowTest, HostLayerReleasedBeforeUse) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto layer = MakeOwnedTestLayer(gpu->device(), 16, 16);
  auto window = MetalWindow::MakeFrom(layer, nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  EXPECT_TRUE(window->supportsReadback());
  [layer release];
  [CATransaction flush];
  EXPECT_FALSE(window->supportsReadback());
  EXPECT_TRUE(Surface::MakeFrom(context, window) == nullptr);
}

/**
 * Verifies that a drawable proxy created while its host layer was alive tolerates the host being
 * destroyed before the drawable is acquired lazily.
 */
TGFX_TEST(MetalWindowTest, HostLayerReleasedBeforeDrawableAcquisition) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto layer = MakeOwnedTestLayer(gpu->device(), 16, 16);
  auto window = MetalWindow::MakeFrom(layer, nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);
  auto proxy = SurfaceProxy(surface.get());
  ASSERT_TRUE(proxy != nullptr);
  EXPECT_TRUE(proxy->getMetalDrawable() == nil);
  [layer release];
  [CATransaction flush];
  EXPECT_TRUE(proxy->getRenderTarget() == nullptr);
  EXPECT_TRUE(proxy->getMetalDrawable() == nil);
}

/**
 * Verifies that an acquired frame keeps its drawable and render target strongly alive after the
 * host layer is destroyed, and releases them when the frame ends.
 */
TGFX_TEST(MetalWindowTest, AcquiredDrawableSurvivesHostRelease) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto layer = MakeOwnedTestLayer(gpu->device(), 16, 16);
  auto window = MetalWindow::MakeFrom(layer, nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);
  auto proxy = SurfaceProxy(surface.get());
  ASSERT_TRUE(proxy != nullptr);
  auto renderTarget = proxy->getRenderTarget();
  ASSERT_TRUE(renderTarget != nullptr);
  auto drawable = proxy->getMetalDrawable();
  ASSERT_TRUE(drawable != nil);
  [layer release];
  [CATransaction flush];
  EXPECT_EQ(proxy->getRenderTarget(), renderTarget);
  EXPECT_TRUE(proxy->getMetalDrawable() == drawable);
  renderTarget = nullptr;
  proxy->releaseDrawable();
  EXPECT_FALSE(proxy->hasRenderTarget());
  EXPECT_TRUE(proxy->getMetalDrawable() == nil);
}

/**
 * Verifies that dropping a recording after its host layer was destroyed neither keeps the window
 * alive nor leaves the pending batch referencing the deallocated layer, and that a later
 * submission drains the dropped batch cleanly.
 */
TGFX_TEST(MetalWindowTest, DroppedRecordingReleasesWindowAfterHostRelease) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  auto layer = MakeOwnedTestLayer(gpu->device(), 16, 16);
  auto window = MetalWindow::MakeFrom(layer, nullptr, nullptr, false);
  ASSERT_TRUE(window != nullptr);
  std::weak_ptr<Window> weakWindow = window;
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  ASSERT_TRUE(recording != nullptr);

  surface = nullptr;
  window = nullptr;
  [layer release];
  [CATransaction flush];
  EXPECT_FALSE(weakWindow.expired());
  recording = nullptr;
  EXPECT_TRUE(weakWindow.expired());
  auto offscreen = Surface::Make(context, 8, 8);
  ASSERT_TRUE(offscreen != nullptr);
  offscreen->getCanvas()->clear(Color::Black());
  context->flushAndSubmit(true);
}

/**
 * Verifies that the factory-created default device stays alive: MetalWindow::MakeFrom(layer)
 * without an explicit device creates a TGFX MetalDevice that has no other owner, and callers
 * rely on window->getDevice() to keep it alive.
 */
TGFX_TEST(MetalWindowTest, FactoryDefaultDeviceStaysAlive) {
  auto layer = [CAMetalLayer layer];
  layer.device = MTLCreateSystemDefaultDevice();
  layer.drawableSize = CGSizeMake(16, 16);
  auto window = MetalWindow::MakeFrom(layer);
  ASSERT_TRUE(window != nullptr);
  auto device = window->getDevice();
  EXPECT_TRUE(device != nullptr);
  auto context = device->lockContext();
  EXPECT_TRUE(context != nullptr);
  device->unlock();
}

}  // namespace tgfx
