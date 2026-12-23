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

#include "tgfx/gpu/Device.h"
#include <unordered_map>
#include "core/utils/Log.h"
#include "core/utils/SingleOwner.h"
#include "core/utils/UniqueID.h"
#include "gpu/DeviceRegistry.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {

namespace {
struct RegistryEntry {
  Device* device = nullptr;
  std::weak_ptr<Device> weakDevice = {};
};

std::mutex registryLocker = {};
std::unordered_map<DeviceKey, RegistryEntry, DeviceKeyHash> deviceRegistry = {};
}  // namespace

Device::Device(std::unique_ptr<GPU> gpu) : _gpu(gpu.release()), _uniqueID(UniqueID::Next()) {
  DEBUG_ASSERT(_gpu != nullptr);
}

Device::~Device() {
  delete context;
  delete _gpu;
  std::lock_guard<std::mutex> autoLock(registryLocker);
  // The weak_ptr of this device has already expired, so identify the entry by the raw pointer.
  // The number of live devices is single-digit, so a linear scan is fine.
  for (auto it = deviceRegistry.begin(); it != deviceRegistry.end(); ++it) {
    if (it->second.device == this) {
      deviceRegistry.erase(it);
      break;
    }
  }
}

std::shared_ptr<Device> Device::RegisterNative(const std::shared_ptr<Device>& device,
                                               const DeviceKey& key) {
  if (device == nullptr) {
    return nullptr;
  }
  std::lock_guard<std::mutex> autoLock(registryLocker);
  auto result = deviceRegistry.find(key);
  if (result != deviceRegistry.end()) {
    auto existing = result->second.weakDevice.lock();
    if (existing != nullptr) {
      return existing;
    }
    deviceRegistry.erase(result);
  }
  deviceRegistry[key] = {device.get(), device};
  return device;
}

std::shared_ptr<Device> Device::FindNative(const DeviceKey& key) {
  std::lock_guard<std::mutex> autoLock(registryLocker);
  auto result = deviceRegistry.find(key);
  if (result != deviceRegistry.end()) {
    auto device = result->second.weakDevice.lock();
    if (device != nullptr) {
      return device;
    }
    deviceRegistry.erase(result);
  }
  return nullptr;
}

std::vector<std::shared_ptr<Device>> Device::GetAllNative() {
  std::lock_guard<std::mutex> autoLock(registryLocker);
  std::vector<std::shared_ptr<Device>> devices = {};
  for (auto it = deviceRegistry.begin(); it != deviceRegistry.end();) {
    auto device = it->second.weakDevice.lock();
    if (device != nullptr) {
      devices.push_back(std::move(device));
      ++it;
    } else {
      it = deviceRegistry.erase(it);
    }
  }
  return devices;
}

void Device::markContextLost() {
  auto expected = LostState::Active;
  if (!_lostState.compare_exchange_strong(expected, LostState::CleanupPending,
                                          std::memory_order_acq_rel)) {
    return;
  }
  // The context and its caches are touched only under locker: markContextLost() can run on any
  // thread (a lost context marks every registered device), while the render thread reads the same
  // caches once it owns the context. The cleanup is therefore deferred to the next point that
  // already holds the lock, so no thread clears a cache another one is using.
}

void Device::flushLostCleanupLocked() {
  auto expected = LostState::CleanupPending;
  if (!_lostState.compare_exchange_strong(expected, LostState::Cleaned,
                                          std::memory_order_acq_rel)) {
    return;
  }
  if (context != nullptr) {
    // Only unlock() already owns the context. An idle device can also reach cleanup through
    // lockContext() or backend destruction, with just the device lock held.
    if (!contextLocked) {
      SINGLE_OWNER_ACQUIRE(*context->singleOwner);
    }
    context->onDeviceLost();
    if (!contextLocked) {
      SINGLE_OWNER_RELEASE(*context->singleOwner);
    }
  }
}

Context* Device::lockContext() {
  locker.lock();
  const auto lostState = _lostState.load(std::memory_order_acquire);
  if (lostState != LostState::Active) {
    if (lostState == LostState::CleanupPending) {
      // A loss reported while the device was idle has no unlock() to consume its cleanup. Try to
      // make the backend context current once, while it still can; backends that need no current
      // context flush directly under the lock.
      const bool contextCurrent = onLockContext();
      if (contextCurrent || canFlushLostCleanupWithoutContext()) {
        flushLostCleanupLocked();
      }
      if (contextCurrent) {
        onUnlockContext();
      }
    }
    locker.unlock();
    return nullptr;
  }
  contextLocked = onLockContext();
  if (!contextLocked) {
    // The backend may have detected loss during this lock attempt.
    if (canFlushLostCleanupWithoutContext()) {
      flushLostCleanupLocked();
    }
    locker.unlock();
    return nullptr;
  }
  if (context == nullptr) {
    context = new Context(this, _gpu);
  }
  SINGLE_OWNER_ACQUIRE(*context->singleOwner);
  return context;
}

void Device::unlock() {
  // The frame's last quiescent point: the lock is held, this thread still owns the context and the
  // backend context is still current, so a loss reported mid-frame drops its GPU objects here
  // instead of racing the next frame or releasing them without a current context.
  flushLostCleanupLocked();
  if (contextLocked) {
    SINGLE_OWNER_RELEASE(*context->singleOwner);
    contextLocked = false;
    onUnlockContext();
  }
  locker.unlock();
}

bool Device::canFlushLostCleanupWithoutContext() const {
  return false;
}

bool Device::onLockContext() {
  return true;
}

void Device::onUnlockContext() {
}

}  // namespace tgfx
