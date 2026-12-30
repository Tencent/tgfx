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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, either express
//  or implied. see the license for the specific language governing permissions and limitations
//  under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>
#include "core/AtlasManager.h"
#include "core/AtlasStrikeCache.h"
#include "core/utils/BlockAllocator.h"
#include "gpu/DrawingManager.h"
#include "gpu/GlobalCache.h"
#include "gpu/ProxyProvider.h"
#include "gpu/VertexProvider.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/resources/ResourceKey.h"
#include "gtest/gtest.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
#include "utils/TestUtils.h"

namespace tgfx {

namespace {
std::shared_ptr<Program> MakeIdleProgram() {
  // The cache tests exercise the bookkeeping only: a program without a pipeline and uniform data
  // is enough to own a cache entry.
  return std::make_shared<Program>(nullptr, nullptr, nullptr);
}

BytesKey ProgramKeyOf(uint32_t value) {
  BytesKey key = {};
  key.write(value);
  return key;
}

// A provider whose vertex generation stays in flight long enough for the test to lose the device
// while a worker is still writing. It keeps no allocator reference of its own, so nothing but the
// task can keep the vertex memory alive.
class SlowVertexProvider : public VertexProvider {
 public:
  explicit SlowVertexProvider(std::atomic<bool>* finished)
      : VertexProvider(nullptr), finished(finished) {
  }

  size_t vertexCount() const override {
    return 4096;
  }

  void getVertices(float* vertices) const override {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    for (size_t index = 0; index < vertexCount(); ++index) {
      vertices[index] = 1.0f;
    }
    finished->store(true);
  }

 private:
  std::atomic<bool>* finished = nullptr;
};
}  // namespace

#ifdef TGFX_TEST_ACCESS_PRIVATE
namespace {
class AtlasTestCodec final : public ImageCodec {
 public:
  AtlasTestCodec() : ImageCodec(4, 4) {
  }

 protected:
  bool onReadPixels(ColorType, AlphaType, size_t, std::shared_ptr<ColorSpace>,
                    void*) const override {
    return true;
  }
};

class RejectingAtlasTask final : public AtlasUploadTask {
 public:
  using AtlasUploadTask::AtlasUploadTask;

  bool addCell(BlockAllocator*, std::shared_ptr<ImageCodec>, const Point&) override {
    ++attempts;
    return false;
  }

  int attempts = 0;
};
}  // namespace

TGFX_TEST(AtlasUploadTest, AtlasGlyphCanRetryAfterUploadFailure) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->atlasManager();
  // Start with an empty page so the next reservation uses the proxy with the rejecting task.
  manager->releaseAll();
  auto format = MaskFormat::RGBA;
  const auto& proxies = manager->getTextureProxies(format);
  AtlasLocator first = {};
  ASSERT_TRUE(manager->addCellToAtlas({format, 4, 4}, manager->nextFlushToken(), &first));
  auto proxy = proxies[first.pageIndex()];
  ASSERT_NE(proxy, nullptr);
  DrawingManager drawing(context);
  AtlasGlyph glyph = {};
  auto offset = Point::Make(3, 7);
  auto codec = std::make_shared<AtlasTestCodec>();
  {
    RejectingAtlasTask reject(proxy);
    drawing.atlasTaskMap[proxy.get()] = &reject;
    EXPECT_FALSE(drawing.addAtlasGlyph(format, codec, offset, &glyph));
    EXPECT_EQ(reject.attempts, 1);
    EXPECT_FALSE(manager->hasGlyph(format, &glyph));
    EXPECT_EQ(glyph.offset, Point::Make(0, 0));
    drawing.atlasTaskMap.clear();
  }
  EXPECT_TRUE(drawing.addAtlasGlyph(format, codec, offset, &glyph));
  EXPECT_TRUE(manager->hasGlyph(format, &glyph));
  EXPECT_EQ(glyph.offset, offset);
  ASSERT_EQ(drawing.getDrawingBuffer()->atlasTasks.size(), 1u);
  EXPECT_EQ(drawing.getDrawingBuffer()->atlasTasks.front()->cellTasks.size(), 1u);
}

TGFX_TEST(AtlasUploadTest, AtlasPageAllocationFailureKeepsPagesAligned) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  AtlasGenerationCounter generation;
  // A zero width is rejected by both the hardware buffer and texture proxy factories.
  auto atlas =
      Atlas::Make(context->proxyProvider(), PixelFormat::ALPHA_8, 0, 16, 16, 16, &generation);
  AtlasLocator locator = {};
  EXPECT_FALSE(
      atlas->addToAtlas({MaskFormat::A8, 4, 4}, AtlasTokenTracker().nextToken(), &locator));
  EXPECT_TRUE(atlas->pages.empty());
  EXPECT_TRUE(atlas->getTextureProxies().empty());
  EXPECT_FALSE(locator.plotLocator().isValid());
}

TGFX_TEST(AtlasUploadTest, AtlasUploadTaskAllocationFailure) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto proxy = context->proxyProvider()->createTextureProxy({}, 16, 16, PixelFormat::RGBA_8888);
  ASSERT_NE(proxy, nullptr);
  DrawingManager drawing(context);
  // Simulate the null result of AtlasUploadTask::Make without exhausting memory.
  EXPECT_EQ(drawing.registerAtlasTask(proxy.get(), nullptr), nullptr);
  EXPECT_TRUE(drawing.atlasTaskMap.empty());
  EXPECT_TRUE(drawing.getDrawingBuffer()->atlasTasks.empty());
  EXPECT_TRUE(
      drawing.addAtlasCellTask(proxy, Point::Make(1, 1), std::make_shared<AtlasTestCodec>()));
  EXPECT_EQ(drawing.atlasTaskMap.size(), 1u);
}

TGFX_TEST(AtlasUploadTest, AtlasFullWithAllPlotsInUseRejectsNewCell) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  AtlasGenerationCounter generation;
  auto atlas =
      Atlas::Make(context->proxyProvider(), PixelFormat::ALPHA_8, 16, 16, 16, 16, &generation);
  AtlasLocator locator = {};
  auto token = AtlasTokenTracker().nextToken();
  AtlasCell cell{MaskFormat::A8, 14, 14};
  for (uint32_t i = 0; i < PlotLocator::MaxResidentPages; ++i) {
    ASSERT_TRUE(atlas->addToAtlas(cell, token, &locator));
    atlas->setLastUseToken(locator.plotLocator(), token);
  }
  EXPECT_FALSE(atlas->addToAtlas(cell, token, &locator));
  EXPECT_EQ(atlas->getTextureProxies().size(), PlotLocator::MaxResidentPages);
}
#endif

TEST(ProgramCacheTest, ARepeatedKeyReplacesTheCachedProgram) {
  GlobalCache cache(nullptr);
  const auto key = ProgramKeyOf(1);
  auto first = MakeIdleProgram();
  auto second = MakeIdleProgram();
  cache.addProgram(key, first);
  // A second insert under the same key must replace the entry instead of leaving the old program
  // in the eviction list, or a later eviction would erase the new entry.
  cache.addProgram(key, second);
  ASSERT_EQ(cache.findProgram(key), second);

  // Fill the cache. A stale LRU entry for first would evict second one insertion too early.
  constexpr uint32_t capacity = 256;
  for (uint32_t i = 2; i <= capacity; ++i) {
    cache.addProgram(ProgramKeyOf(i), MakeIdleProgram());
  }
  EXPECT_EQ(cache.findProgram(key), second);
  cache.addProgram(ProgramKeyOf(capacity + 1), MakeIdleProgram());
  EXPECT_EQ(cache.findProgram(ProgramKeyOf(2)), nullptr);
}

TEST(ProgramCacheTest, MovingAProgramToAnotherKeyRetiresItsOldEntry) {
  GlobalCache cache(nullptr);
  auto program = MakeIdleProgram();
  cache.addProgram(ProgramKeyOf(1), program);
  cache.addProgram(ProgramKeyOf(2), MakeIdleProgram());
  cache.addProgram(ProgramKeyOf(2), program);
  EXPECT_EQ(cache.findProgram(ProgramKeyOf(1)), nullptr);
  EXPECT_EQ(cache.findProgram(ProgramKeyOf(2)), program);
}

TEST(ProgramCacheTest, DeviceLossDropsTheCachedPrograms) {
  GlobalCache cache(nullptr);
  const auto key = ProgramKeyOf(3);
  cache.addProgram(key, MakeIdleProgram());
  cache.onDeviceLost();
  EXPECT_EQ(cache.findProgram(key), nullptr);
}

TGFX_TEST_PRIVATE(DeviceLostTest, ContextDropsEveryGpuOwner){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  // Populate each owner the cleanup has to reach. The readback proxy allocates nothing up front,
  // so no resource task is pending here: this case covers the owners below, not the tasks a draw
  // leaves in flight.
  ASSERT_TRUE(context->drawingAllocator() != nullptr);
  auto proxy = context->proxyProvider()->createReadbackBufferProxy();
  ASSERT_TRUE(proxy != nullptr);
  context->proxyProvider()->assignProxyUniqueKey(proxy, UniqueKey::Make());
  EXPECT_FALSE(context->proxyProvider()->proxyMap.empty());
  // Atlas creation depends on the backend's maximum texture size and format support. Exercise it
  // when available; the cleanup assertion below is valid either way.
  const bool atlasCreated = context->_atlasManager->initAtlas(MaskFormat::A8);
  if (atlasCreated) {
    EXPECT_TRUE(context->_atlasManager->atlases[0] != nullptr);
  }
  BytesKey strikeKey = {};
  strikeKey.write(1u);
  EXPECT_TRUE(context->atlasStrikeCache()->findOrCreateStrike(strikeKey) != nullptr);

  context->onDeviceLost();

  EXPECT_TRUE(context->_drawingManager->currentBuffer == nullptr);
  EXPECT_TRUE(context->_drawingManager->bufferPool.empty());
  EXPECT_TRUE(context->_drawingManager->compositors.empty());
  EXPECT_TRUE(context->_drawingManager->atlasTaskMap.empty());
  EXPECT_TRUE(context->_drawingManager->pendingWindows.empty());
  EXPECT_TRUE(context->_proxyProvider->proxyMap.empty());
  EXPECT_TRUE(context->_proxyProvider->sharedVertexBuffer == nullptr);
  EXPECT_TRUE(context->_proxyProvider->sharedInstanceBuffer == nullptr);
  EXPECT_TRUE(context->_atlasManager->atlases[0] == nullptr);
  EXPECT_TRUE(context->_atlasStrikeCache->strikes.empty());
  EXPECT_TRUE(context->pendingDrawingBuffers.empty());
})}

TGFX_TEST_PRIVATE(DeviceLostTest, SurfaceOutlivesUnflushedDrawingBuffer){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  auto canvas = surface->getCanvas();
  Paint paint;
  canvas->drawRect(Rect::MakeXYWH(1, 1, 4, 4), paint);
  // Split the batch so the compositor owns both a completed draw op and a pending rect.
  paint.setAntiAlias(!paint.isAntiAlias());
  canvas->drawRect(Rect::MakeXYWH(8, 8, 4, 4), paint);
  ASSERT_FALSE(context->_drawingManager->compositors.empty());
  auto compositor = context->_drawingManager->compositors.back();
  ASSERT_FALSE(compositor->drawOps.empty());
  ASSERT_FALSE(compositor->pendingRects.empty());

  context->onDeviceLost();

  EXPECT_EQ(context->_drawingManager->currentBuffer, nullptr);
  EXPECT_TRUE(compositor->isClosed());
  EXPECT_TRUE(compositor->drawOps.empty());
  EXPECT_TRUE(compositor->pendingRects.empty());
  compositor.reset();
  surface.reset();
})}

// A task a draw leaves in flight owns GPU objects too: the drawing buffer that holds it has to go
// with the device. The readback proxy allocates nothing up front, so this case adds the transfer
// task the owner case above no longer leaves pending.
TGFX_TEST_PRIVATE(DeviceLostTest, ContextDropsAPendingTransferTask){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);

  auto target = RenderTargetProxy::Make(context, 4, 4, false);
  ASSERT_TRUE(target != nullptr);
  auto readback = context->proxyProvider()->createReadbackBufferProxy();
  ASSERT_TRUE(readback != nullptr);
  context->proxyProvider()->assignProxyUniqueKey(readback, UniqueKey::Make());
  auto* drawingManager = context->drawingManager();
  drawingManager->addTransferPixelsTask(target, Rect::MakeWH(4, 4), readback, 4 * 4 * 4);
  // The task lives in the drawing buffer the manager opened for it.
  ASSERT_TRUE(context->_drawingManager->currentBuffer != nullptr);
  EXPECT_FALSE(context->proxyProvider()->proxyMap.empty());

  context->onDeviceLost();

  EXPECT_TRUE(context->_drawingManager->currentBuffer == nullptr);
  EXPECT_TRUE(context->_drawingManager->bufferPool.empty());
  EXPECT_TRUE(context->_proxyProvider->proxyMap.empty());
})}

// A vertex task a draw leaves in flight writes into the vertex allocator of the drawing buffer
// that owns it. That allocator is released before the drawing allocator a provider keeps alive, so
// dropping the buffer for a lost device must wait for the worker by the task's own reference.
TGFX_TEST_PRIVATE(DeviceLostTest, ContextWaitsForAnInFlightVertexTask){TGFX_PRIVATE_ACCESS({
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  std::atomic<bool> finished = false;
  auto provider = context->drawingAllocator()->make<SlowVertexProvider>(&finished);
  ASSERT_TRUE(provider != nullptr);
  auto view = context->proxyProvider()->createVertexBufferProxy(std::move(provider), 0);
  ASSERT_TRUE(view != nullptr);
  const auto& tasks = context->proxyProvider()->sharedVertexBufferTasks;
  if (!tasks.empty()) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (tasks.front()->status() == TaskStatus::Queueing) {
      ASSERT_LT(std::chrono::steady_clock::now(), deadline);
      std::this_thread::yield();
    }
  }

  context->onDeviceLost();

  EXPECT_TRUE(finished.load());
})}

#ifdef TGFX_USE_THREADS
TEST(AsyncVertexSourceTest, DroppingVertexSourceWaitsForRunningWork) {
  BlockAllocator allocator;
  std::atomic<bool> finished = false;
  auto provider = allocator.make<SlowVertexProvider>(&finished);
  std::vector<float> vertices(provider->vertexCount());
  auto task = std::make_shared<VertexProviderTask>(std::move(provider), vertices.data(), nullptr);
  auto queued = std::make_shared<VertexProviderTask>(allocator.make<SlowVertexProvider>(&finished),
                                                     vertices.data(), nullptr);
  std::thread worker([&] { task->wait(); });
  while (task->status() == TaskStatus::Queueing) {
    std::this_thread::yield();
  }
  { AsyncVertexSource source(nullptr, {task, queued}); }
  EXPECT_EQ(queued->status(), TaskStatus::Canceled);
  EXPECT_EQ(task->status(), TaskStatus::Finished);
  worker.join();
}
#endif

TGFX_TEST_PRIVATE(DeviceLostTest, CancelsQueuedVertexWorkWithoutAWorker) {
  TGFX_PRIVATE_ACCESS({
    ContextScope scope;
    auto context = scope.getContext();
    ASSERT_NE(context, nullptr);
    std::atomic<bool> finished = false;
    BlockAllocator allocator;
    auto provider = allocator.make<SlowVertexProvider>(&finished);
    std::vector<float> vertices(provider->vertexCount());
    auto task = std::make_shared<VertexProviderTask>(std::move(provider), vertices.data(), nullptr);
    context->proxyProvider()->sharedVertexBufferTasks.push_back(task);
    context->onDeviceLost();
    EXPECT_EQ(task->status(), TaskStatus::Canceled);
    EXPECT_FALSE(finished.load());
  })
}

}  // namespace tgfx
