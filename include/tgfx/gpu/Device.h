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

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace tgfx {
class Context;
class GPU;
struct DeviceKey;

/**
 * The GPU interface for drawing graphics.
 */
class Device {
 public:
  virtual ~Device();

  /**
   * Returns a global unique ID for this device.
   */
  uint32_t uniqueID() const {
    return _uniqueID;
  }

  /**
   * Locks the rendering context associated with this device. If another thread has already locked
   * the device by lockContext(), a call to lockContext() will block execution until the device
   * is available. The returned context can be used to draw graphics. A nullptr is returned if the
   * context cannot be locked on the calling thread (e.g., the GPU context has been permanently lost
   * due to a GPU reset), and leaves the device unlocked.
   */
  Context* lockContext();

  /**
   * Unlocks the device. After this method is called all subsequent calls on the previously returned
   * context will be invalid and may lead to runtime crash.
   */
  void unlock();

 protected:
  std::mutex locker = {};
  GPU* _gpu = nullptr;
  Context* context = nullptr;
  /// The device-loss lifecycle. One atomic state replaces the former lost/pending pair, so a loss
  /// and its deferred cleanup are published as one transition and cannot be observed half-applied.
  enum class LostState : uint8_t {
    Active,
    CleanupPending,
    Cleaned,
  };
  std::atomic<LostState> _lostState{LostState::Active};

  /// Whether the GPU context has been irreversibly lost.
  bool isContextLost() const {
    return _lostState.load(std::memory_order_acquire) != LostState::Active;
  }

  /**
   * Whether the backend can release cached GPU objects without first making its context current.
   * OpenGL needs a current context; only Vulkan and D3D12 override this to answer true, because
   * their onLockContext() can fail after a loss. Metal and WebGPU never fail onLockContext(), so
   * their cleanup always reaches the current-context path instead.
   */
  virtual bool canFlushLostCleanupWithoutContext() const;

  explicit Device(std::unique_ptr<GPU> gpu);
  virtual bool onLockContext();
  virtual void onUnlockContext();

  /**
   * Marks the device as irreversibly lost and drops the context caches that hold GPU objects. A
   * backend calls this the first time it observes a loss; later calls are ignored. Once set,
   * lockContext() always returns nullptr.
   */
  void markContextLost();

  /**
   * Runs the pending device-lost cleanup. The caller must hold locker and must have the backend
   * context current: the caches it drops own GPU objects, and releasing them without a current
   * context would leak them on the backends that require one.
   */
  void flushLostCleanupLocked();

  /**
   * Registers the given device under the specified native key. If a live device has already been
   * registered under the same key, that device is returned and the given one is not adopted
   * (the caller can safely let it go out of scope). Otherwise the given device is registered
   * and returned. The registration is removed automatically when the device is destroyed. The
   * DeviceKey structure is defined in the internal header src/gpu/DeviceRegistry.h and its
   * layout depends on the GPU backend compiled in.
   */
  static std::shared_ptr<Device> RegisterNative(const std::shared_ptr<Device>& device,
                                                const DeviceKey& key);

  /**
   * Returns the live device registered under the specified native key, or nullptr if there is
   * none.
   */
  static std::shared_ptr<Device> FindNative(const DeviceKey& key);

  /**
   * Returns a snapshot of all live registered devices.
   */
  static std::vector<std::shared_ptr<Device>> GetAllNative();

 private:
  uint32_t _uniqueID = 0;
  bool contextLocked = false;

  friend class ResourceCache;
};
}  // namespace tgfx
