/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "tgfx/gpu/Context.h"
#include <atomic>
#include <cstdlib>
#include <utility>
#include "core/AtlasManager.h"
#include "core/AtlasStrikeCache.h"
#include "core/utils/BlockAllocator.h"
#include "core/utils/Log.h"
#include "core/utils/SingleOwner.h"
#include "core/utils/SlidingWindowTracker.h"
#include "gpu/CompletionCallback.h"
#include "gpu/DrawingManager.h"
#include "gpu/GlobalCache.h"
#include "gpu/ProxyProvider.h"
#include "gpu/ResourceCache.h"
#include "gpu/ShaderCaps.h"
#include "tgfx/core/Clock.h"
#include "tgfx/gpu/GPU.h"

#define ASSERT_OWNER_THREAD ASSERT_SINGLE_OWNER(*singleOwner)

namespace tgfx {

Context::Context(Device* device, GPU* gpu) : _device(device), _gpu(gpu) {
#if DEBUG
  singleOwner = std::make_unique<SingleOwner>();
#endif
  _shaderCaps = new ShaderCaps(gpu);
  _globalCache = new GlobalCache(this);
  _resourceCache = new ResourceCache(this);
  _drawingManager = new DrawingManager(this);
  _proxyProvider = new ProxyProvider(this);
  _atlasManager = new AtlasManager(this);
  _atlasStrikeCache = new AtlasStrikeCache();
}

Context::~Context() {
  _proxyProvider->releaseAll();
  delete _atlasManager;
  delete _drawingManager;
  delete _globalCache;
  delete _proxyProvider;
  delete _resourceCache;
  delete _shaderCaps;
  delete _atlasStrikeCache;
}

Backend Context::backend() const {
  ASSERT_OWNER_THREAD;
  return _gpu->info()->backend;
}

BlockAllocator* Context::drawingAllocator() const {
  ASSERT_OWNER_THREAD;
  return _drawingManager->drawingAllocator();
}

bool Context::wait(const BackendSemaphore& waitSemaphore) {
  ASSERT_OWNER_THREAD;
  auto semaphore = gpu()->importBackendSemaphore(waitSemaphore);
  if (semaphore == nullptr) {
    return false;
  }
  gpu()->queue()->waitSemaphore(std::move(semaphore));
  return true;
}

std::unique_ptr<Recording> Context::flush() {
  ASSERT_OWNER_THREAD;
  _atlasManager->preFlush();
  auto drawingBuffer = _drawingManager->flush();
  if (drawingBuffer == nullptr) {
    return nullptr;
  }
  _atlasManager->postFlush();
  _proxyProvider->purgeExpiredProxies();
  // The pending queue keeps the buffer and its frames alive until submitted; the Recording
  // keeps the windows alive.
  pendingDrawingBuffers.push_back(drawingBuffer);
  return std::unique_ptr<Recording>(new Recording(uniqueID(), drawingBuffer->uniqueID(),
                                                  drawingBuffer->generation(),
                                                  _drawingManager->takePendingWindows()));
}

std::shared_ptr<DrawingBuffer> Context::getDrawingBuffer(const Recording* recording) const {
  if (recording == nullptr) {
    return nullptr;
  }
  if (recording->contextID != uniqueID()) {
    LOGE(
        "Context::getDrawingBuffer() Recording was created by a different Context and cannot be "
        "submitted.");
    return nullptr;
  }
  for (const auto& drawingBuffer : pendingDrawingBuffers) {
    if (drawingBuffer->uniqueID() == recording->drawingBufferID &&
        drawingBuffer->generation() == recording->generation) {
      return drawingBuffer;
    }
  }
  return nullptr;
}

bool Context::submit(std::unique_ptr<Recording> recording, bool syncCpu,
                     BackendSemaphore* signalSemaphore) {
  return submitRecording(recording.get(), syncCpu, signalSemaphore);
}

bool Context::submit(std::unique_ptr<Recording> recording, bool syncCpu,
                     BackendSemaphore* signalSemaphore, std::function<void()> callback) {
  return submitRecording(recording.get(), syncCpu, signalSemaphore, std::move(callback));
}

bool Context::submitRecording(const Recording* recording, bool syncCpu,
                              BackendSemaphore* signalSemaphore, std::function<void()> callback) {
  ASSERT_OWNER_THREAD;
  if (signalSemaphore != nullptr) {
    *signalSemaphore = {};
  }
  CompletionCallback completion(std::move(callback));
  auto queue = gpu()->queue();
  _resourceCache->processUnreferencedResources();
  auto targetBuffer = getDrawingBuffer(recording);
  bool targetSubmitted = false;
  std::shared_ptr<Semaphore> pendingFence = nullptr;
  if (targetBuffer != nullptr) {
    while (!pendingDrawingBuffers.empty()) {
      auto drawingBuffer = pendingDrawingBuffers.front();
      queue->advanceFrameTime();
      _resourceCache->syncFrameTime();
      bool isLast = (drawingBuffer == targetBuffer);
      if (pendingFence != nullptr) {
        queue->waitSemaphore(std::move(pendingFence));
        pendingFence = nullptr;
      }
      auto encoder = drawingBuffer->prepareEncoding();
      if (encoder == nullptr) {
        LOGE("Context::submit() Failed to create a command encoder; dropping the drawing batch.");
        // Frames acquired for this batch were never submitted, so their proxies must release them.
        drawingBuffer->deliverFrames(this, false);
        queue->submit(nullptr);
        drawingBuffer->reset();
        _resourceCache->purgeAsNeeded();
      } else {
        auto commandBuffer = drawingBuffer->encode(std::move(encoder));
        _resourceCache->recordFrameAndPurge();
        std::shared_ptr<Semaphore> batchSemaphore = nullptr;
        if (commandBuffer != nullptr && (!isLast || signalSemaphore != nullptr)) {
          batchSemaphore = queue->insertSemaphore();
        }
        // Some backends need the frame usage and null submission to reclaim resources if
        // encoding started but could not finish (for example, Vulkan acquired images).
        drawingBuffer->attachFrameUsages(this);
        drawingBuffer->schedulePresents(this);
        CommandQueue::SubmitResult submitResult = CommandQueue::SubmitResult::Failed;
        if (commandBuffer != nullptr) {
          if (isLast && completion) {
            submitResult =
                queue->submitWithCompletion(std::move(commandBuffer), completion.release());
          } else {
            submitResult = queue->submit(std::move(commandBuffer));
          }
        } else {
          queue->submit(nullptr);
        }
        bool canDeliver = submitResult == CommandQueue::SubmitResult::Submitted ||
                          submitResult == CommandQueue::SubmitResult::SubmittedWithoutSignal;
        drawingBuffer->completeSubmission(canDeliver);
        auto batchSignalReady =
            batchSemaphore != nullptr &&
            (submitResult == CommandQueue::SubmitResult::Submitted ||
             (submitResult == CommandQueue::SubmitResult::SubmittedWithoutSignal &&
              queue->signalSucceeded(batchSemaphore.get())));
        if (isLast) {
          targetSubmitted = submitResult != CommandQueue::SubmitResult::Failed;
          if (batchSignalReady) {
            *signalSemaphore = gpu()->stealBackendSemaphore(std::move(batchSemaphore));
          }
        } else if (batchSignalReady) {
          pendingFence = std::move(batchSemaphore);
        }
        drawingBuffer->deliverFrames(this, canDeliver);
      }
      pendingDrawingBuffers.pop_front();
      if (isLast) {
        break;
      }
    }
  }
  if (syncCpu) {
    queue->waitUntilCompleted();
  }
  return targetSubmitted;
}

bool Context::flushAndSubmit(bool syncCpu) {
  ASSERT_OWNER_THREAD;
  auto recording = flush();
  return (recording != nullptr || syncCpu) && submitRecording(recording.get(), syncCpu, nullptr);
}

void Context::onDeviceLost() {
  ASSERT_OWNER_THREAD;
  // The programs own pipelines on the device that is gone; the drawing batches, proxy uploads,
  // atlases and resource cache own the rest. Drop the owners that reference GPU objects before the
  // resource cache so nothing keeps a lost-device object alive.
  _globalCache->onDeviceLost();
  _proxyProvider->releaseAll();
  _drawingManager->releaseAll();
  _atlasManager->releaseAll();
  _atlasStrikeCache->releaseAll();
  _resourceCache->releaseAll();
  pendingDrawingBuffers.clear();
}

void Context::checkAsyncWorkCompletion() {
  ASSERT_OWNER_THREAD;
  gpu()->queue()->pollCompletion();
}

size_t Context::memoryUsage() const {
  ASSERT_OWNER_THREAD;
  return _resourceCache->getResourceBytes();
}

size_t Context::purgeableBytes() const {
  ASSERT_OWNER_THREAD;
  return _resourceCache->getPurgeableBytes();
}

size_t Context::cacheLimit() const {
  ASSERT_OWNER_THREAD;
  return _resourceCache->cacheLimit();
}

void Context::setCacheLimit(size_t bytesLimit) {
  ASSERT_OWNER_THREAD;
  _resourceCache->setCacheLimit(bytesLimit);
}

size_t Context::resourceExpirationFrames() const {
  ASSERT_OWNER_THREAD;
  return _resourceCache->expirationFrames();
}

void Context::setResourceExpirationFrames(size_t frames) {
  ASSERT_OWNER_THREAD;
  _resourceCache->setExpirationFrames(frames);
}

void Context::purgeResourcesNotUsedSince(std::chrono::steady_clock::time_point purgeTime) {
  ASSERT_OWNER_THREAD;
  _resourceCache->purgeNotUsedSince(purgeTime);
}

bool Context::purgeResourcesUntilMemoryTo(size_t bytesLimit) {
  ASSERT_OWNER_THREAD;
  return _resourceCache->purgeUntilMemoryTo(bytesLimit);
}

}  // namespace tgfx
