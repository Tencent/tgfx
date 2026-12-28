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

  void assignUniqueKey(const UniqueKey& key) {
    uniqueKey = key;
    if (resource != nullptr) {
      resource->assignUniqueKey(key);
    }
  }

  // An empty key opts out of batch allocation. A matching key only describes compatible
  // storage. The allocator must still prove that the two lifetimes do not overlap.
  ScratchKey getScratchKey() const {
    if (resource || pendingAllocation || !uniqueKey.empty()) {
      return {};
    }
    return onGetScratchKey();
  }

 protected:
  virtual ScratchKey onGetScratchKey() const {
    return {};
  }

  // View state that can be reset on a cache hit but must match when proxies share a live resource.
  virtual uint32_t getScratchViewKey() const {
    return 0;
  }

  const std::shared_ptr<Resource>& getOrCreateResource() const {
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
