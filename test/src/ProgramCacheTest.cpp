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

#include <memory>
#include "core/AtlasManager.h"
#include "core/AtlasStrikeCache.h"
#include "gpu/DrawingManager.h"
#include "gpu/GlobalCache.h"
#include "gpu/ProxyProvider.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/resources/ResourceKey.h"
#include "gtest/gtest.h"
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
}  // namespace

TEST(ProgramCacheTest, ARepeatedKeyReplacesTheCachedProgram) {
  GlobalCache cache(nullptr);
  const auto key = ProgramKeyOf(1);
  auto first = MakeIdleProgram();
  auto second = MakeIdleProgram();
  cache.addProgram(key, first);
  // A second insert under the same key must replace the entry instead of leaving the old program
  // in the eviction list, or a later eviction would erase the new entry.
  cache.addProgram(key, second);
  auto cached = cache.findProgram(key);
  ASSERT_NE(cached, nullptr);
  EXPECT_EQ(cached.get(), second.get());
}

TEST(ProgramCacheTest, AFailedKeyIsRememberedUntilTheCacheIsCleared) {
  GlobalCache cache(nullptr);
  const auto key = ProgramKeyOf(7);
  EXPECT_FALSE(cache.isProgramFailed(key));
  cache.markProgramFailed(key);
  EXPECT_TRUE(cache.isProgramFailed(key));
  EXPECT_EQ(cache.programStats().failedHits, 1u);
  // A successful build for the same key supersedes the negative entry.
  cache.addProgram(key, MakeIdleProgram());
  EXPECT_FALSE(cache.isProgramFailed(key));
  cache.markProgramFailed(key);
  cache.clearPrograms();
  EXPECT_FALSE(cache.isProgramFailed(key));
}

TEST(ProgramCacheTest, DeviceLossDropsTheCachedProgramsAndFailures) {
  GlobalCache cache(nullptr);
  const auto key = ProgramKeyOf(3);
  cache.addProgram(key, MakeIdleProgram());
  cache.markProgramFailed(ProgramKeyOf(5));
  cache.onDeviceLost();
  EXPECT_EQ(cache.findProgram(key), nullptr);
  EXPECT_FALSE(cache.isProgramFailed(ProgramKeyOf(5)));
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

// A task a draw leaves in flight owns GPU objects too: the drawing buffer that holds it has to go
// with the device. The readback proxy allocates nothing up front, so this case adds the transfer
// task the owner case above no longer leaves pending.
TGFX_TEST_PRIVATE(DeviceLostTest, ContextDropsAPendingTransferTask) {
  TGFX_PRIVATE_ACCESS({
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
  })
}

}  // namespace tgfx
