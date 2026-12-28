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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <memory>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace tgfx {
enum class ResourceUsage { Normal, MayEscape };
class ResourceProxy;
class RenderTargetProxy;

/**
 * Prepares the batch in execution order, then groups compatible proxies for lazy allocation.
 * Only weak references are retained here so ownership can be checked after uploads complete.
 */
class ResourceAllocator {
 public:
  // Register an existing owning reference in task order.
  template <typename Proxy>
  void acquire(const std::shared_ptr<Proxy>& proxy, ResourceUsage usage = ResourceUsage::Normal) {
    if (!proxy) {
      return;
    }
    if (owner.usage == ResourceUsage::MayEscape) {
      usage = ResourceUsage::MayEscape;
    }
    if constexpr (std::is_convertible_v<Proxy*, ResourceProxy*>) {
      acquireResource(proxy, &proxy, usage);
    } else {
      auto previous = std::exchange(owner, Owner{proxy, usage});
      proxy->prepare(this);
      owner = std::move(previous);
    }
  }

  // Require a stable member address, so temporaries and const rvalues are rejected.
  template <typename Proxy>
  void acquire(const std::shared_ptr<Proxy>&& proxy,
               ResourceUsage usage = ResourceUsage::Normal) = delete;

 private:
  friend class DrawingBuffer;
  friend class RenderTargetProxy;

  // During a composite's prepare(), distinguish its members from direct task references.
  struct Owner {
    std::weak_ptr<void> proxy;
    ResourceUsage usage = ResourceUsage::Normal;
  };

  struct Interval {
    std::weak_ptr<ResourceProxy> proxy;
    size_t start = 0;
    size_t end = 0;
    // Count strong references held by the batch, independently of task visits.
    long references = 0;
    bool multipleFirstUses = false;
    bool mayEscape = false;
  };

  struct Member {
    std::weak_ptr<void> owner;
    size_t intervalIndex;
    long references = 1;
  };

  ResourceAllocator() = default;
  ResourceAllocator(const ResourceAllocator&) = delete;
  ResourceAllocator& operator=(const ResourceAllocator&) = delete;

  template <typename Task>
  void prepareTask(const Task& task) {
    task->prepare(this);
    ++taskIndex;
  }

  void beginRenderTasks() {
    firstRenderTaskIndex = taskIndex;
  }

  void assign();

  void acquireView(const RenderTargetProxy* target, const std::shared_ptr<ResourceProxy>& view);
  void acquireResource(const std::shared_ptr<ResourceProxy>& proxy, const void* slot,
                       ResourceUsage usage);
  size_t record(const std::shared_ptr<ResourceProxy>& proxy, ResourceUsage usage);
  void recordUse(Interval& interval, ResourceUsage usage) const;

  Owner owner = {};
  std::vector<Member> members = {};
  std::vector<Interval> intervals = {};
  size_t firstRenderTaskIndex = 0;
  size_t taskIndex = 0;
  std::unordered_map<const ResourceProxy*, size_t> indices = {};
  std::unordered_map<const void*, size_t> memberIndices = {};
};
}  // namespace tgfx
