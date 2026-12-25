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
#include <vector>

namespace tgfx {
enum class ResourceUsage { Normal, MayEscape };
class ResourceProxy;

/**
 * Tracks closed resource lifetimes in execution order. The plan only holds weak references, so
 * submitting an earlier recording or dropping a snapshot can release a proxy before assignment.
 */
class ResourceAllocator {
 private:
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

 public:
  class Plan {
   private:
    friend class ResourceAllocator;
    std::vector<Member> members = {};
    std::vector<Interval> intervals = {};
    size_t firstRenderTaskIndex = 0;
  };

  explicit ResourceAllocator(Plan& plan);
  ResourceAllocator(const ResourceAllocator&) = delete;
  ResourceAllocator& operator=(const ResourceAllocator&) = delete;

  template <typename Task>
  void gatherTask(const Task& task) {
    task->gatherResources(this);
    ++taskIndex;
  }

  void beginRenderTasks() {
    plan.firstRenderTaskIndex = taskIndex;
  }

  void addResource(const std::shared_ptr<ResourceProxy>& proxy, ResourceUsage usage);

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
    auto index = plan.members.size();
    if (owner.use_count() > 1) {
      // Only shared owners can be reached from multiple bindings.
      auto [it, inserted] = memberIndices.try_emplace(slot, index);
      if (!inserted) {
        auto& member = plan.members[it->second];
        ++member.references;
        recordUse(plan.intervals[member.intervalIndex], usage);
        return;
      }
    }
    plan.members.push_back({owner, record(child, usage)});
  }

  static bool Assign(Plan plan);

 private:
  size_t record(const std::shared_ptr<ResourceProxy>& proxy, ResourceUsage usage);
  void recordUse(Interval& interval, ResourceUsage usage) const;

  Plan& plan;
  size_t taskIndex = 0;
  std::unordered_map<const ResourceProxy*, size_t> indices = {};
  std::unordered_map<const void*, size_t> memberIndices = {};
};
}  // namespace tgfx
