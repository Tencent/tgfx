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

#pragma once

#include <chrono>
#include <deque>
#include <memory>
#include "tgfx/gpu/Backend.h"
#include "tgfx/gpu/Device.h"
#include "tgfx/gpu/Recording.h"

namespace tgfx {
class GlobalCache;
class ResourceCache;
class DrawingManager;
class DrawingBuffer;
class GPU;
class ResourceProvider;
class ProxyProvider;
class BlockAllocator;
class SlidingWindowTracker;
class AtlasManager;
class CommandBuffer;
class ShaderCaps;
class AtlasStrikeCache;
class SingleOwner;

/**
 * Context is responsible for creating and managing GPU resources, as well as issuing drawing
 * commands. It is not thread-safe and should only be used from the single thread where it was
 * locked from the Device. After unlocking the Context from the Device, do not use it further as
 * this may result in undefined behavior.
 */
class Context {
 public:
  /**
   * Creates a new Context with the specified device and GPU backend.
   */
  Context(Device* device, GPU* gpu);

  ~Context();

  /**
   * Returns the associated device.
   */
  Device* device() const {
    return _device;
  }

  /**
   * Returns the GPU backend type of this context.
   */
  Backend backend() const;

  /**
   * Returns the shader capability info of the backend GPU.
   */
  const ShaderCaps* shaderCaps() const {
    return _shaderCaps;
  }

  /**
   * Returns the GPU instance associated with this context.
   */
  GPU* gpu() const {
    return _gpu;
  }

  /**
   * Returns the unique ID of the Context.
   */
  uint32_t uniqueID() const {
    return _device->uniqueID();
  }

  /**
   * Returns the number of bytes consumed by internal gpu caches.
   */
  size_t memoryUsage() const;

  /**
   * Returns the number of bytes held by purgeable resources.
   */
  size_t purgeableBytes() const;

  /**
   * Returns the size of the Context's gpu memory cache limit in bytes. The default value is 512MB.
   */
  size_t cacheLimit() const;

  /**
   * Sets the size of the Context's gpu memory cache limit in bytes. If the new limit is lower than
   * the current limit, the cache will try to free resources to get under the new limit.
   */
  void setCacheLimit(size_t bytesLimit);

  /**
   * Returns the number of frames (valid flushes) after which unused GPU resources are considered
   * expired. A 'frame' is defined as a non-empty flush where actual rendering work is performed and
   * commands are submitted to the GPU. If a GPU resource is not used for more than this number of
   * frames, it will be automatically purged from the cache. The default value is 120 frames.
   */
  size_t resourceExpirationFrames() const;

  /**
   * Sets the number of frames (valid flushes) after which unused GPU resources are considered
   * expired. If the new value is lower than the current value, the cache will try to free resources
   * that haven't been used for more than the new number of frames.
   */
  void setResourceExpirationFrames(size_t frames);

  /**
   * Purges GPU resources that haven't been used since the passed point in time.
   * @param purgeTime A time point returned by std::chrono::steady_clock::now() or
   * std::chrono::steady_clock::now() - std::chrono::milliseconds(msNotUsed).
   */
  void purgeResourcesNotUsedSince(std::chrono::steady_clock::time_point purgeTime);

  /**
   * Purges GPU resources from the cache until the specified bytesLimit is reached, or until all
   * purgeable resources have been removed. Returns true if the total resource usage does not exceed
   * bytesLimit after purging.
   * @param bytesLimit The target maximum number of bytes after purging.
   */
  bool purgeResourcesUntilMemoryTo(size_t bytesLimit);

  /**
   * Inserts a GPU semaphore that the current GPU-backed API must wait on before executing any more
   * commands on the GPU. The context will take ownership of the underlying semaphore and delete it
   * once it has been signaled and waited on. If this call returns false, then the GPU back-end will
   * not wait on the passed semaphore, and the client will still own the semaphore. Returns true if
   * GPU is waiting on the semaphore.
   */
  bool wait(const BackendSemaphore& waitSemaphore);

  /**
   * Flushes all pending drawing operations for this context into a Recording object and returns it.
   * The flush fixes the batch, including its window presentations. A call to Context::submit is
   * always required to ensure work is actually sent to the GPU. Returns nullptr if there are no
   * pending drawing operations.
   */
  std::unique_ptr<Recording> flush();

  /**
   * Submits the provided recording object to the GPU for execution. The recording must have been
   * created by this context via a call to Context::flush(). Batches recorded before the target
   * recording are submitted first. Window frames of each batch are presented after its commands.
   * A batch is discarded without presentation if it cannot be encoded or enqueued, or the backend
   * detects that its outputs cannot be delivered.
   *
   * If signalSemaphore is not nullptr, a new semaphore is created and assigned to it only when the
   * target batch was submitted and its signal was successfully encoded; the signal covers the
   * target batch's commands. The caller owns the underlying native semaphore and must release it
   * after waiting, and must not wait on it when the batch was not submitted or the signal could not
   * be encoded.
   * @param recording The recording to submit, which also submits earlier pending batches in order.
   * @param syncCpu Whether to wait for submitted work to complete before returning.
   * @param signalSemaphore Optional output for a semaphore signaled after the target batch.
   * @return True if the target batch was submitted.
   */
  bool submit(std::unique_ptr<Recording> recording, bool syncCpu = false,
              BackendSemaphore* signalSemaphore = nullptr);

  /**
   * Submits a Recording with an optional completion notification. A backend that cannot provide
   * the notification rejects the call with false, clears the semaphore output, and leaves pending
   * batches unsubmitted. An empty callback behaves the same as the overload without a callback.
   *
   * A nonempty callback is invoked once for a submitted target, subject to the polling and
   * lifetime requirements below. If this call returns false, the callback is not invoked.
   * Completed confirms that the target executed successfully; it does not report on earlier
   * batches. OpenGL, WebGL, and WebGPU provide only queue progress: QueueProgress means a fence
   * was reached or a queue completion request resolved. It does not confirm that the target was
   * accepted, executed, or safe to publish. These backends never report Completed. Error may also
   * mean that the progress notification itself failed.
   *
   * Metal dispatches the callback on a completion thread; Vulkan and D3D12 normally dispatch it
   * from a queue-owned thread. WebGPU uses the browser event loop. OpenGL and WebGL poll on the
   * thread that owns the context during a subsequent submission or a wait for completion. On
   * WebGL, fence progress requires returning control to the browser before polling again. A
   * callback may run before submit() returns, for example if progress tracking cannot be started.
   *
   * Do not read the semaphore output from the callback before submit() returns. Do not access this
   * Context, lock or destroy its Device, or wait for GPU work on the same queue in the callback.
   * Dispatch work that needs the Context to the thread that locks it. The callback does not
   * change semaphore ownership, and the semaphore may not be signaled if execution fails.
   * Pending callbacks may be dropped when the Device is destroyed or, for OpenGL and WebGL, when
   * the context can no longer be polled.
   *
   * @param recording The target recording, which also submits earlier pending batches in order.
   * @param syncCpu Whether to wait for submitted work to complete before returning.
   * @param signalSemaphore Optional output for a semaphore signaled after the target batch.
   * @param completion Optional callback for the target's execution result or queue progress.
   * @return True if the target batch was submitted, not whether execution succeeded.
   */
  bool submit(std::unique_ptr<Recording> recording, bool syncCpu, BackendSemaphore* signalSemaphore,
              RecordingCompletion completion);

  /**
   * Flushes pending drawing operations and submits the resulting batch to the GPU. Returns false
   * if there are no pending operations or the resulting batch could not be encoded or submitted.
   * @param syncCpu Whether to wait for submitted work to complete before returning.
   */
  bool flushAndSubmit(bool syncCpu = false);

  GlobalCache* globalCache() const {
    return _globalCache;
  }

  ResourceCache* resourceCache() const {
    return _resourceCache;
  }

  DrawingManager* drawingManager() const {
    return _drawingManager;
  }

  BlockAllocator* drawingAllocator() const;

  ProxyProvider* proxyProvider() const {
    return _proxyProvider;
  }

  AtlasManager* atlasManager() const {
    return _atlasManager;
  }

  AtlasStrikeCache* atlasStrikeCache() const {
    return _atlasStrikeCache;
  }

 private:
  std::shared_ptr<DrawingBuffer> getDrawingBuffer(const Recording* recording) const;
  bool submitRecording(const Recording* recording, bool syncCpu, BackendSemaphore* signalSemaphore,
                       RecordingCompletion completion = {});

  Device* _device = nullptr;
  GPU* _gpu = nullptr;
  ShaderCaps* _shaderCaps = nullptr;
  GlobalCache* _globalCache = nullptr;
  ResourceCache* _resourceCache = nullptr;
  DrawingManager* _drawingManager = nullptr;
  ProxyProvider* _proxyProvider = nullptr;
  AtlasManager* _atlasManager = nullptr;
  AtlasStrikeCache* _atlasStrikeCache = nullptr;
  std::deque<std::shared_ptr<DrawingBuffer>> pendingDrawingBuffers = {};

#if DEBUG
  std::unique_ptr<SingleOwner> singleOwner;
  friend class Device;
#endif
};

}  // namespace tgfx
