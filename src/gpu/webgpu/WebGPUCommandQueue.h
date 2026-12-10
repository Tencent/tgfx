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

#pragma once

#include <webgpu/webgpu.h>
#include "tgfx/gpu/CommandQueue.h"

namespace tgfx {

class WebGPUGPU;

/**
 * WebGPU command queue implementation.
 */
class WebGPUCommandQueue : public CommandQueue {
 public:
  explicit WebGPUCommandQueue(WebGPUGPU* gpu);
  ~WebGPUCommandQueue() override {
    if (queue) {
      wgpuQueueRelease(queue);
    }
  }

  WGPUQueue webgpuQueue() const {
    return queue;
  }

  SubmitResult submit(std::shared_ptr<CommandBuffer> commandBuffer) override;

  void writeBuffer(std::shared_ptr<GPUBuffer> buffer, size_t bufferOffset, const void* data,
                   size_t dataSize) override;

  void writeTexture(std::shared_ptr<Texture> texture, const Rect& rect, const void* pixels,
                    size_t rowBytes) override;

  std::shared_ptr<Semaphore> insertSemaphore() override;

  void waitSemaphore(std::shared_ptr<Semaphore> semaphore) override;

  void waitUntilCompleted() override;

 private:
  bool supportsRecordingCompletion() const override {
    return true;
  }

  SubmitResult submitWithCompletion(std::shared_ptr<CommandBuffer> commandBuffer,
                                    RecordingCompletion completion) override;

  WebGPUGPU* _gpu = nullptr;
  WGPUQueue queue = nullptr;
};

}  // namespace tgfx
