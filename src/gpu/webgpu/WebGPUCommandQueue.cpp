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

#include "WebGPUCommandQueue.h"
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include "WebGPUBuffer.h"
#include "WebGPUCommandBuffer.h"
#include "WebGPUGPU.h"
#include "WebGPUTexture.h"
#include "WebGPUUtil.h"
#include "core/utils/Log.h"
#include "gpu/CompletionCallback.h"

namespace tgfx {

struct WebGPUCompletionRegistry {
  std::mutex mutex;
  std::unordered_map<uint64_t, CompletionCallback> callbacks;
  uint64_t nextID = 1;
};

namespace {
struct WebGPUCompletionData {
  std::shared_ptr<WebGPUCompletionRegistry> registry;
  uint64_t id = 0;
};

void OnSubmittedWorkDone(WGPUQueueWorkDoneStatus status, void* userdata) {
  std::unique_ptr<WebGPUCompletionData> data(static_cast<WebGPUCompletionData*>(userdata));
  if (status != WGPUQueueWorkDoneStatus_Success) {
    LOGE("WebGPUCommandQueue: queue work done failed with status %d.", static_cast<int>(status));
  }
  CompletionCallback callback;
  {
    std::lock_guard<std::mutex> lock(data->registry->mutex);
    auto it = data->registry->callbacks.find(data->id);
    if (it != data->registry->callbacks.end()) {
      callback = std::move(it->second);
      data->registry->callbacks.erase(it);
    }
  }
  callback.invoke();
}
}  // namespace

WebGPUCommandQueue::WebGPUCommandQueue(WebGPUGPU* gpu)
    : completions(std::make_shared<WebGPUCompletionRegistry>()), _gpu(gpu) {
  queue = wgpuDeviceGetQueue(gpu->device());
}

WebGPUCommandQueue::~WebGPUCommandQueue() {
  std::unordered_map<uint64_t, CompletionCallback> pending;
  {
    std::lock_guard<std::mutex> lock(completions->mutex);
    pending.swap(completions->callbacks);
  }
  pending.clear();
  if (queue) {
    wgpuQueueRelease(queue);
  }
}

CommandQueue::SubmitResult WebGPUCommandQueue::submit(
    std::shared_ptr<CommandBuffer> commandBuffer) {
  return submitWithCompletion(std::move(commandBuffer), {});
}

CommandQueue::SubmitResult WebGPUCommandQueue::submitWithCompletion(
    std::shared_ptr<CommandBuffer> commandBuffer, std::function<void()> callback) {
  CompletionCallback completion(std::move(callback));
  if (!commandBuffer) {
    return SubmitResult::Failed;
  }
  auto webgpuCommandBuffer = std::static_pointer_cast<WebGPUCommandBuffer>(commandBuffer);
  auto cmdBuffer = webgpuCommandBuffer->webgpuCommandBuffer();
  if (cmdBuffer == nullptr) {
    return SubmitResult::Failed;
  }
  wgpuQueueSubmit(queue, 1, &cmdBuffer);
  if (completion) {
    auto data = std::make_unique<WebGPUCompletionData>();
    data->registry = completions;
    {
      std::lock_guard<std::mutex> lock(completions->mutex);
      data->id = completions->nextID++;
      completions->callbacks.emplace(data->id, std::move(completion));
    }
    wgpuQueueOnSubmittedWorkDone(queue, OnSubmittedWorkDone, data.release());
  }
  _gpu->processUnreferencedResources();
  return SubmitResult::Submitted;
}

void WebGPUCommandQueue::writeBuffer(std::shared_ptr<GPUBuffer> buffer, size_t bufferOffset,
                                     const void* data, size_t dataSize) {
  if (!buffer || !data || dataSize == 0) {
    return;
  }
  auto webgpuBuffer = std::static_pointer_cast<WebGPUBuffer>(buffer);
  wgpuQueueWriteBuffer(queue, webgpuBuffer->webgpuBuffer(), bufferOffset, data, dataSize);
}

void WebGPUCommandQueue::writeTexture(std::shared_ptr<Texture> texture, const Rect& rect,
                                      const void* pixels, size_t rowBytes) {
  if (!texture || !pixels) {
    LOGE("WebGPUCommandQueue::writeTexture() invalid parameters: texture=%p, pixels=%p",
         static_cast<void*>(texture.get()), pixels);
    return;
  }
  auto webgpuTexture = std::static_pointer_cast<WebGPUTexture>(texture);
  auto wgpuTexture = webgpuTexture->webgpuTexture();
  if (wgpuTexture == nullptr) {
    LOGE("WebGPUCommandQueue::writeTexture() webgpuTexture is null");
    return;
  }

  auto bytesPerPixel = WGPUTextureFormatBytesPerPixel(webgpuTexture->webgpuFormat());
  auto width = static_cast<uint32_t>(rect.width());
  auto height = static_cast<uint32_t>(rect.height());
  if (rowBytes == 0) {
    rowBytes = width * bytesPerPixel;
  }

  WGPUImageCopyTexture destination = {};
  destination.texture = wgpuTexture;
  destination.origin = {static_cast<uint32_t>(rect.x()), static_cast<uint32_t>(rect.y()), 0};

  WGPUTextureDataLayout dataLayout = {};
  dataLayout.offset = 0;
  dataLayout.bytesPerRow = static_cast<uint32_t>(rowBytes);
  dataLayout.rowsPerImage = height;

  WGPUExtent3D writeSize = {width, height, 1};

  wgpuQueueWriteTexture(queue, &destination, pixels, rowBytes * height, &dataLayout, &writeSize);
}

std::shared_ptr<Semaphore> WebGPUCommandQueue::insertSemaphore() {
  // WebGPU has no cross-queue synchronization support.
  return nullptr;
}

void WebGPUCommandQueue::waitSemaphore(std::shared_ptr<Semaphore>) {
  // WebGPU has no cross-queue synchronization support.
}

void WebGPUCommandQueue::waitUntilCompleted() {
  // No-op: WebGPU has no synchronous GPU fence API. Callers that need to wait for GPU completion
  // (e.g., readback) must use requestMapAsync() + Asyncify which implicitly waits for submitted
  // work to finish before the buffer becomes mappable.
}

}  // namespace tgfx
