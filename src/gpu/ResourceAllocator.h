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
/**
 * Prepares the batch in execution order, then groups compatible proxies for lazy allocation.
 * Only weak references are retained here so ownership can be checked after uploads complete.
 */
class ResourceAllocator {
 public:
  // Register an existing owning reference in task order.
  template <typename Proxy>
  void acquire(const std::shared_ptr<Proxy>& proxy, ResourceUsage usage = ResourceUsage::Normal) {
    if (proxy) {
      if constexpr (std::is_convertible_v<Proxy*, ResourceProxy*>) {
        record(proxy, usage);
      } else {
        proxy->visitResources(ProxyVisitor<Proxy>{this, proxy, usage});
      }
    }
  }

 private:
  friend class DrawingBuffer;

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

  template <typename Proxy>
  struct ProxyVisitor {
    ResourceAllocator* resources;
    const std::shared_ptr<Proxy>& owner;
    ResourceUsage usage;

    template <typename Child>
    void operator()(std::shared_ptr<Child> Proxy::*field) const {
      const auto& child = owner.get()->*field;
      resources->addMember(owner, child, &child, usage);
    }

    // A render target can expose its own texture interface or forward another proxy's.
    void asResource(const std::shared_ptr<ResourceProxy>& view) const {
      if (!view) {
        return;
      }
      if (!owner.owner_before(view) && !view.owner_before(owner)) {
        resources->record(view, usage);
      } else {
        resources->addMember(owner, view, owner.get(), usage);
      }
    }
  };

  // The slot identifies a retained dependency and must stay stable during collection.
  // For shareable resources, each distinct shared_ptr member contributes one strong reference.
  // A repeated visit still extends the resource's lifetime to the current task.
  template <typename Owner, typename Child>
  void addMember(const std::shared_ptr<Owner>& owner, const std::shared_ptr<Child>& child,
                 const void* slot, ResourceUsage usage) {
    if (!child) {
      return;
    }
    if (child->getScratchKey().empty()) {
      // Keep the timeline, but never share a resource whose owner was not tracked.
      record(child, ResourceUsage::MayEscape);
      return;
    }
    auto index = members.size();
    if (owner.use_count() > 1) {
      // Only shared owners can be reached through multiple fields.
      auto [it, inserted] = memberIndices.try_emplace(slot, index);
      if (!inserted) {
        auto& member = members[it->second];
        ++member.references;
        recordUse(intervals[member.intervalIndex], usage);
        return;
      }
    }
    members.push_back({owner, record(child, usage)});
  }

  size_t record(const std::shared_ptr<ResourceProxy>& proxy, ResourceUsage usage);
  void recordUse(Interval& interval, ResourceUsage usage) const;

  std::vector<Member> members = {};
  std::vector<Interval> intervals = {};
  size_t firstRenderTaskIndex = 0;
  size_t taskIndex = 0;
  std::unordered_map<const ResourceProxy*, size_t> indices = {};
  std::unordered_map<const void*, size_t> memberIndices = {};
};
}  // namespace tgfx
