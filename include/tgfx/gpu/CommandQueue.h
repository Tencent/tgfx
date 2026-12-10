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

#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include "tgfx/core/Rect.h"
#include "tgfx/gpu/CommandBuffer.h"
#include "tgfx/gpu/GPUBuffer.h"
#include "tgfx/gpu/Semaphore.h"
#include "tgfx/gpu/Texture.h"

namespace tgfx {
/**
 * CommandQueue is an interface for managing the execution of encoded commands on the GPU.
 * The primary queue can be accessed via the GPU::queue() method.
 */
class CommandQueue {
 public:
  /**
   * Describes the outcome of a submission.
   */
  enum class SubmitResult {
    /**
     * The command buffer was not submitted.
     */
    Failed,
    /**
     * The command buffer was submitted and every requested signal was encoded.
     */
    Submitted,
    /**
     * The command buffer was submitted, but at least one requested signal could not be encoded.
     * Other requested signals may still have been encoded.
     */
    SubmittedWithoutSignal,
    /**
     * The command buffer was enqueued, but its outputs cannot be delivered because the queue
     * could not track completion or the device was lost. Do not present or export a signal.
     */
    SubmittedWithoutOutputs,
  };

  virtual ~CommandQueue() = default;

  /**
   * Writes data to the specified GPUBuffer at the given offset. The size of the data must not
   * exceed the size of the buffer.
   * @param buffer The GPUBuffer to write to.
   * @param bufferOffset The offset in the buffer where the data should be written.
   * @param data Pointer to the data to write.
   * @param size The size of the data in bytes.
   */
  virtual void writeBuffer(std::shared_ptr<GPUBuffer> buffer, size_t bufferOffset, const void* data,
                           size_t size) = 0;

  /**
   * Writes pixel data to the texture within the specified rectangle. The pixel data is copied
   * before this call returns — the caller does not need to keep the pixels pointer valid
   * afterwards. The pixel data must match the texture's pixel format, and the rectangle must be
   * fully contained within the texture's dimensions. If the texture has mipmaps, you should call
   * CommandEncoder's generateMipmapsForTexture() method after writing the pixels, as mipmaps will
   * not be generated automatically.
   */
  virtual void writeTexture(std::shared_ptr<Texture> texture, const Rect& rect, const void* pixels,
                            size_t rowBytes) = 0;

  /**
   * Schedules the execution of the specified command buffer on the GPU.
   */
  virtual SubmitResult submit(std::shared_ptr<CommandBuffer> commandBuffer) = 0;

  /**
   * Inserts a Semaphore into the command queue. Metal, Vulkan, and D3D12 enqueue signals for all
   * pending semaphores after the commands of the next submit() call. Discarding that submission
   * drops its pending signals. A signal that could not be enqueued or executed must not be waited
   * on. OpenGL instead inserts a fence immediately, covering only commands issued before this
   * call. Multiple semaphores may be inserted without replacing earlier ones.
   * @return The new semaphore, or nullptr if it could not be created or is unsupported.
   */
  virtual std::shared_ptr<Semaphore> insertSemaphore() = 0;

  /**
   * Inserts a GPU wait operation into the command queue, making the GPU wait until the specified
   * semaphore is signaled before executing subsequent commands.
   */
  virtual void waitSemaphore(std::shared_ptr<Semaphore> semaphore) = 0;

  /**
   * Blocks the current thread until all previously submitted commands in this queue have completed
   * execution on the GPU.
   */
  virtual void waitUntilCompleted() = 0;

 protected:
  std::chrono::steady_clock::time_point frameTime() const {
    return _frameTime;
  }

  virtual std::chrono::steady_clock::time_point completedFrameTime() const {
    return _frameTime;
  }

  void advanceFrameTime() {
    _frameTime = std::chrono::steady_clock::now();
  }

  std::chrono::steady_clock::time_point _frameTime = {};

 private:
  virtual bool signalSucceeded(const Semaphore*) const {
    return false;
  }

  virtual SubmitResult submitWithCompletion(std::shared_ptr<CommandBuffer> commandBuffer,
                                            std::function<void()> callback) {
    auto result = submit(std::move(commandBuffer));
    if (callback) {
      callback();
    }
    return result;
  }

  virtual void pollCompletion() {
  }

  friend class Context;
  friend class GlobalCache;
  friend class GPU;
  friend class ResourceCache;
};
}  // namespace tgfx
