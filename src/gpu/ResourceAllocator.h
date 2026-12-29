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
#include <vector>

namespace tgfx {
// MayEscape protects textures a callback can retain independently of its proxy.
enum class ResourceUsage { Normal, MayEscape };
class RenderTargetProxy;
class ResourceProxy;

/**
 * Prepares the batch in execution order, then groups compatible proxies for lazy allocation.
 * Only weak references are retained here so ownership can be checked after uploads complete.
 */
class ResourceAllocator {
 public:
  // Register each owning reference once, even when several tasks use the same resource.
  template <typename Proxy>
  void acquire(const std::shared_ptr<Proxy>& proxy, ResourceUsage usage = ResourceUsage::Normal) {
    if (!proxy) {
      return;
    }
    bool reusable = allowChildReuse && usage == ResourceUsage::Normal;
    if constexpr (std::is_base_of_v<ResourceProxy, Proxy>) {
      recordResource(proxy, reusable);
    } else if constexpr (std::is_base_of_v<RenderTargetProxy, Proxy>) {
      auto texture = proxy->asTextureProxy();
      if (!texture) {
        return;
      }
      // A texture-backed target normally exposes two interfaces of the same object.
      // Only a wrapper forwarding a separate texture needs the composite ownership check.
      bool forwarded = proxy.owner_before(texture) || texture.owner_before(proxy);
      recordResource(texture, reusable && (!forwarded || proxy.use_count() == 1));
    } else {
      // A shared composite can outlive its last task. Still visit every child to
      // record its lifetime, but keep the entire subtree out of the reuse pool.
      auto previous = allowChildReuse;
      allowChildReuse = reusable && proxy.use_count() == 1;
      proxy->prepare(this);
      allowChildReuse = previous;
    }
  }

  // A temporary reference does not represent ownership by the batch.
  template <typename Proxy>
  void acquire(const std::shared_ptr<Proxy>&& proxy,
               ResourceUsage usage = ResourceUsage::Normal) = delete;

 private:
  friend class DrawingBuffer;

  struct Interval {
    std::weak_ptr<ResourceProxy> proxy;
    size_t start = 0;
    size_t end = 0;
    long references = 0;
    bool reuseAllowed = true;
#if DEBUG
    std::vector<const void*> tasks = {};
#endif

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

  void recordResource(const std::shared_ptr<ResourceProxy>& proxy, bool reusable);
  void assign();

#if DEBUG
  const void* currentTask = nullptr;
#endif
  bool allowChildReuse = true;
  std::vector<Interval> intervals = {};
  size_t firstRenderTaskIndex = 0;
  size_t taskIndex = 0;
  std::unordered_map<const ResourceProxy*, size_t> indices = {};
};
}  // namespace tgfx
