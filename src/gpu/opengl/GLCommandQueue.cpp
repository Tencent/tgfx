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

#include "GLCommandQueue.h"
#include <utility>
#include "GLTexture.h"
#include "core/utils/Log.h"
#include "core/utils/PixelFormatUtil.h"
#include "gpu/opengl/GLBuffer.h"
#include "gpu/opengl/GLGPU.h"
#include "gpu/opengl/GLSemaphore.h"
#include "gpu/opengl/GLUtil.h"
#include "tgfx/core/Buffer.h"

namespace tgfx {

void GLCommandQueue::writeBuffer(std::shared_ptr<GPUBuffer> buffer, size_t bufferOffset,
                                 const void* data, size_t size) {
  if (gpu->isReleased()) {
    return;
  }
  if (data == nullptr || size == 0) {
    LOGE("GLCommandQueue::writeBuffer() data is null or size is zero!");
    return;
  }
  if (bufferOffset + size > buffer->size()) {
    LOGE("GLCommandQueue::writeBuffer() size exceeds buffer size!");
    return;
  }
  auto gl = gpu->functions();
  auto glBuffer = std::static_pointer_cast<GLBuffer>(buffer);
  auto target = GLBuffer::GetTarget(glBuffer->usage());
  DEBUG_ASSERT(target != 0);
  gl->bindBuffer(target, glBuffer->bufferID());
  gl->bufferSubData(target, static_cast<GLintptr>(bufferOffset), static_cast<GLsizeiptr>(size),
                    data);
}

void GLCommandQueue::writeTexture(std::shared_ptr<Texture> texture, const Rect& rect,
                                  const void* pixels, size_t rowBytes) {
  if (gpu->isReleased()) {
    return;
  }
  if (texture == nullptr || rect.isEmpty() || !(texture->usage() & TextureUsage::TEXTURE_BINDING)) {
    return;
  }
  auto gl = gpu->functions();
  auto caps = gpu->caps();
  if (caps->flushBeforeWritePixels) {
    gl->flush();
  }
  auto glTexture = static_cast<GLTexture*>(texture.get());
  auto state = gpu->state();
  state->bindTexture(glTexture);
  const auto& textureFormat = caps->getTextureFormat(glTexture->format());
  auto bytesPerPixel = PixelFormatBytesPerPixel(glTexture->format());
  gl->pixelStorei(GL_UNPACK_ALIGNMENT, static_cast<int>(bytesPerPixel));
  int x = static_cast<int>(rect.x());
  int y = static_cast<int>(rect.y());
  int width = static_cast<int>(rect.width());
  int height = static_cast<int>(rect.height());
  // the number of pixels, not bytes
  gl->pixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<int>(rowBytes / bytesPerPixel));
  gl->texSubImage2D(glTexture->target(), 0, x, y, width, height, textureFormat.externalFormat,
                    textureFormat.externalType, pixels);
  gl->pixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

CommandQueue::SubmitResult GLCommandQueue::submit(std::shared_ptr<CommandBuffer> commandBuffer) {
  return submitWithCompletion(std::move(commandBuffer), {});
}

CommandQueue::SubmitResult GLCommandQueue::submitWithCompletion(
    std::shared_ptr<CommandBuffer> commandBuffer, std::function<void()> callback) {
  CompletionCallback completion(std::move(callback));
  if (gpu->isReleased()) {
    return SubmitResult::Failed;
  }
  pollCompletions();
  gpu->processUnreferencedResources();
  auto gl = gpu->functions();
  std::shared_ptr<GLSemaphore> completionFence = nullptr;
  bool signalFailed = false;
  {
    std::lock_guard<std::mutex> lock(submissionMutex);
    if (gpu->isReleased() || contextLost) {
      return SubmitResult::Failed;
    }
    if (commandBuffer == nullptr) {
      pendingSignalSemaphores.clear();
      gpu->state()->reset();
      return SubmitResult::Failed;
    }
    for (const auto& semaphore : pendingSignalSemaphores) {
      DEBUG_ASSERT(semaphore->_glSync == nullptr);
      semaphore->_glSync = makeSync();
      if (semaphore->_glSync == nullptr) {
        LOGE("GLCommandQueue::submit() Failed to create a semaphore fence.");
        signalFailed = true;
      }
    }
    pendingSignalSemaphores.clear();
    if (completion) {
      auto sync = gl->clientWaitSync != nullptr ? makeSync() : nullptr;
      if (sync != nullptr) {
        completionFence = gpu->makeResource<GLSemaphore>(sync);
      } else {
        LOGE("GLCommandQueue::submit() Failed to create a completion fence.");
      }
    }
  }
  gl->flush();
  // OpenGL commands execute in order after glFlush(). Once glFlush() returns, all previously
  // submitted commands are guaranteed to be ahead in the GPU pipeline. So the frame submitted
  // in the previous submit() call is now safe for resource reuse.
  completedTime = lastSubmittedFrameTime;
  lastSubmittedFrameTime = _frameTime;
  // Reset GL state every frame to avoid interference with external GL calls.
  gpu->resetGLState();
  {
    std::lock_guard<std::mutex> lock(submissionMutex);
    if (contextLost) {
      return SubmitResult::SubmittedWithoutOutputs;
    }
    if (completionFence != nullptr) {
      pendingCompletions.push_back({std::move(completionFence), std::move(completion)});
    }
  }
  return signalFailed ? SubmitResult::SubmittedWithoutSignal : SubmitResult::Submitted;
}

std::chrono::steady_clock::time_point GLCommandQueue::completedFrameTime() const {
  return completedTime;
}

std::shared_ptr<Semaphore> GLCommandQueue::insertSemaphore() {
  auto gl = gpu->functions();
  std::lock_guard<std::mutex> lock(submissionMutex);
  if (gpu->isReleased() || contextLost || gl->waitSync == nullptr || gl->fenceSync == nullptr ||
      gl->deleteSync == nullptr) {
    return nullptr;
  }
  auto semaphore = gpu->makeResource<GLSemaphore>(nullptr);
  pendingSignalSemaphores.push_back(semaphore);
  return semaphore;
}

bool GLCommandQueue::signalSucceeded(const Semaphore* semaphore) const {
  return semaphore != nullptr && static_cast<const GLSemaphore*>(semaphore)->glSync() != nullptr;
}

void* GLCommandQueue::makeSync() const {
  auto gl = gpu->functions();
  if (gl->fenceSync == nullptr || gl->deleteSync == nullptr) {
    return nullptr;
  }
  return gl->fenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}

void GLCommandQueue::waitSemaphore(std::shared_ptr<Semaphore> semaphore) {
  if (gpu->isReleased()) {
    return;
  }
  if (semaphore == nullptr) {
    return;
  }
  auto gl = gpu->functions();
  auto glSync = std::static_pointer_cast<GLSemaphore>(semaphore)->glSync();
  if (glSync == nullptr || gl->waitSync == nullptr) {
    LOGE("GLCommandQueue::waitSemaphore() The semaphore or GPU wait is unavailable.");
    return;
  }
#if defined(__EMSCRIPTEN__)
  auto timeoutLo = static_cast<uint32_t>(GL_TIMEOUT_IGNORED & 0xFFFFFFFFull);
  auto timeoutHi = static_cast<uint32_t>(GL_TIMEOUT_IGNORED >> 32);
  gl->waitSync(glSync, 0, timeoutLo, timeoutHi);
#else
  gl->waitSync(glSync, 0, GL_TIMEOUT_IGNORED);
#endif
}

void GLCommandQueue::waitUntilCompleted() {
  if (gpu->isReleased()) {
    return;
  }
  auto gl = gpu->functions();
  gl->finish();
  pollCompletions();
}

void GLCommandQueue::abandonPendingWork() {
  std::deque<PendingCompletion> pending;
  {
    std::lock_guard<std::mutex> lock(submissionMutex);
    contextLost = true;
    pendingSignalSemaphores.clear();
    pending.swap(pendingCompletions);
  }
  pending.clear();
}

void GLCommandQueue::pollCompletion() {
  pollCompletions();
  gpu->processUnreferencedResources();
}

void GLCommandQueue::pollCompletions() {
  if (gpu->isReleased()) {
    return;
  }
  auto gl = gpu->functions();
  while (true) {
    CompletionCallback completion;
    {
      std::lock_guard<std::mutex> lock(submissionMutex);
      if (pendingCompletions.empty()) {
        return;
      }
      auto& pending = pendingCompletions.front();
      if (auto sync = pending.fence->glSync()) {
#if defined(__EMSCRIPTEN__)
        auto status = gl->clientWaitSync(sync, 0, 0, 0);
#else
        auto status = gl->clientWaitSync(sync, 0, 0);
#endif
        if (status == GL_TIMEOUT_EXPIRED) {
          return;
        }
        if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED) {
          LOGE("GLCommandQueue::pollCompletions() wait failed: 0x%X",
               static_cast<unsigned>(status));
        }
      }
      completion = std::move(pending.callback);
      pendingCompletions.pop_front();
    }
    completion.invoke();
  }
}

}  // namespace tgfx
