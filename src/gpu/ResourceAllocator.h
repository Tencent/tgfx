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
#include <unordered_map>
#include <utility>
#include <vector>

namespace tgfx {
// MayEscape protects textures a callback can retain independently of its proxy.
enum class ResourceUsage { Normal, MayEscape };
class ResourceProxy;

/**
 * Prepares the batch in execution order, then groups compatible proxies for lazy allocation.
 * Only weak references are retained here so ownership can be checked after uploads complete.
 */
class ResourceAllocator {
 public:
  // Register one owning reference in the current task. Composite proxies expose their
  // dependencies through prepare(), while resource proxies contribute a single use.
  void acquire(const std::shared_ptr<ResourceProxy>& proxy,
               ResourceUsage usage = ResourceUsage::Normal);

  template <typename Proxy>
  auto acquire(const std::shared_ptr<Proxy>& proxy, ResourceUsage usage = ResourceUsage::Normal)
      -> decltype(proxy->prepare(this)) {
    if (!proxy) {
      return;
    }
    if (owner.usage == ResourceUsage::MayEscape) {
      usage = ResourceUsage::MayEscape;
    }
    auto previous = std::exchange(owner, Owner{proxy, usage});
    proxy->prepare(this);
    owner = std::move(previous);
  }

  // A temporary reference does not represent ownership by the batch.
  template <typename Proxy>
  void acquire(const std::shared_ptr<Proxy>&& proxy,
               ResourceUsage usage = ResourceUsage::Normal) = delete;

 private:
  friend class DrawingBuffer;

  struct Owner {
    std::weak_ptr<void> proxy;
    ResourceUsage usage = ResourceUsage::Normal;
  };

  struct CompositeUse {
    std::weak_ptr<void> owner;
    // Number of batch references to this composite, counted separately from its child.
    long uses = 1;
  };

  struct Interval {
    std::weak_ptr<ResourceProxy> proxy;
    size_t start = 0;
    size_t end = 0;
    // Each composite contributes one child reference even when several tasks share it.
    long references = 0;
    bool multipleFirstUses = false;
    bool mayEscape = false;
    std::vector<CompositeUse> composites = {};
#if DEBUG
    std::vector<const void*> tasks = {};
#endif

    void addOwner(const std::weak_ptr<void>& owner);
    bool canShare() const;
  };

  explicit ResourceAllocator(size_t taskCount = 0) {
    intervals.reserve(taskCount);
    indices.reserve(taskCount);
  }
  ResourceAllocator(const ResourceAllocator&) = delete;
  ResourceAllocator& operator=(const ResourceAllocator&) = delete;

  template <typename Task>
  void prepareTask(const Task& task) {
#if DEBUG
    currentTask = &*task;
#endif
    task->prepare(this);
    ++taskIndex;
  }

  void beginRenderTasks() {
    firstRenderTaskIndex = taskIndex;
  }

  void assign();

#if DEBUG
  const void* currentTask = nullptr;
#endif
  Owner owner = {};
  std::vector<Interval> intervals = {};
  size_t firstRenderTaskIndex = 0;
  size_t taskIndex = 0;
  std::unordered_map<const ResourceProxy*, size_t> indices = {};
};
}  // namespace tgfx
