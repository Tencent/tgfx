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

#pragma once

#include <deque>
#include <functional>
#include <mutex>
#include <vector>
#include "gpu/CompletionCallback.h"
#include "tgfx/gpu/CommandQueue.h"

namespace tgfx {
class GLGPU;
class GLSemaphore;

class GLCommandQueue : public CommandQueue {
 public:
  explicit GLCommandQueue(GLGPU* gpu) : gpu(gpu) {
  }

  std::chrono::steady_clock::time_point completedFrameTime() const override;

  void writeBuffer(std::shared_ptr<GPUBuffer> buffer, size_t bufferOffset, const void* data,
                   size_t size) override;

  void writeTexture(std::shared_ptr<Texture> texture, const Rect& rect, const void* pixels,
                    size_t rowBytes) override;

  SubmitResult submit(std::shared_ptr<CommandBuffer>) override;

  std::shared_ptr<Semaphore> insertSemaphore() override;

  void waitSemaphore(std::shared_ptr<Semaphore> semaphore) override;

  void waitUntilCompleted() override;

  /**
   * Discards queued semaphore signals and settles pending callbacks without calling GL functions.
   */
  void abandonPendingWork();

 private:
  bool signalSucceeded(const Semaphore* semaphore) const override;
  SubmitResult submitWithCompletion(std::shared_ptr<CommandBuffer> commandBuffer,
                                    std::function<void()> callback) override;
  void pollCompletion() override;
  void* makeSync() const;
  void pollCompletions();

  struct PendingCompletion {
    std::shared_ptr<GLSemaphore> fence = nullptr;
    CompletionCallback callback;
  };

  GLGPU* gpu = nullptr;
  std::chrono::steady_clock::time_point completedTime = {};
  std::chrono::steady_clock::time_point lastSubmittedFrameTime = {};
  std::mutex submissionMutex;
  std::vector<std::shared_ptr<GLSemaphore>> pendingSignalSemaphores = {};
  std::deque<PendingCompletion> pendingCompletions = {};
  bool contextLost = false;
};
}  // namespace tgfx
