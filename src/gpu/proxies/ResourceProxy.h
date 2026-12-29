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

#include <algorithm>
#include <optional>
#include <vector>
#include "core/utils/Log.h"
#include "gpu/resources/Resource.h"

namespace tgfx {
/**
 * The base class for all proxy-derived objects. It defers the acquisition of resources until they
 * are actually required.
 */
class ResourceProxy {
 public:
  virtual ~ResourceProxy() = default;

  /**
   * Retrieves the context associated with this ResourceProxy.
   */
  virtual Context* getContext() const {
    return context;
  }

  const UniqueKey& getUniqueKey() const {
    return uniqueKey;
  }

  void assignUniqueKey(const UniqueKey& key) {
    uniqueKey = key;
    if (resource != nullptr) {
      resource->assignUniqueKey(key);
    }
  }

 protected:
  // A proxy must opt in to both storage and live view compatibility. A cache hit may
  // reset view state, whereas sharing a live resource requires identical state.
  virtual std::optional<uint32_t> onGetBatchViewKey() const {
    return std::nullopt;
  }

  virtual ScratchKey onGetScratchKey() const {
    return {};
  }

  const std::shared_ptr<Resource>& getOrCreateResource() const {
#if DEBUG
    // Only planned resources need validation. Effects created while encoding may
    // legitimately allocate independent textures outside prepare().
    DEBUG_ASSERT(!encodingTask || preparedTasks.empty() ||
                 std::find(preparedTasks.begin(), preparedTasks.end(), encodingTask) !=
                     preparedTasks.end());
#endif
    if (!resource) {
      assignResource(pendingAllocation ? pendingAllocation->getOrCreate(this) : instantiate());
    }
    return resource;
  }

  void assignResource(std::shared_ptr<Resource> value) const {
    if (!value) {
      return;
    }
    if (!uniqueKey.empty()) {
      value->assignUniqueKey(uniqueKey);
    }
    resource = std::move(value);
    pendingAllocation.reset();
  }

  Context* context = nullptr;
  mutable std::shared_ptr<Resource> resource = nullptr;
  UniqueKey uniqueKey;

  explicit ResourceProxy(std::shared_ptr<Resource> resource) : resource(std::move(resource)) {
  }

  ResourceProxy() = default;

 private:
  std::optional<uint32_t> batchViewKey() const {
    if (resource || pendingAllocation || !uniqueKey.empty()) {
      return std::nullopt;
    }
    return onGetBatchViewKey();
  }

#if DEBUG
  inline static thread_local const void* encodingTask = nullptr;
  std::vector<const void*> preparedTasks = {};
  friend class DrawingBuffer;
#endif

  // Each proxy releases its reference once bound. Until then, any sharing proxy can
  // initialize the resource or retry a failed allocation.
  struct PendingAllocation {
    std::shared_ptr<Resource> getOrCreate(const ResourceProxy* proxy) {
      if (!resource) {
        resource = proxy->instantiate();
      }
      return resource;
    }

    std::shared_ptr<Resource> resource = nullptr;
  };
  // Lazy binding changes backing storage only, so const access can consume this state.
  mutable std::shared_ptr<PendingAllocation> pendingAllocation = nullptr;

  virtual std::shared_ptr<Resource> instantiate() const {
    return nullptr;
  }

  friend class ResourceAllocator;
  friend class ResourceTask;
  friend class ShapeBufferUploadTask;
  friend class ProxyProvider;
  friend class GPUHairlineProxy;
  friend class HairlineBufferUploadTask;
};
}  // namespace tgfx
