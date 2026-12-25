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

#include "ResourceAllocator.h"
#include <queue>
#include "gpu/proxies/ResourceProxy.h"

namespace tgfx {
ResourceAllocator::ResourceAllocator(Plan& plan) : plan(plan) {
  DEBUG_ASSERT(plan.intervals.empty());
}

void ResourceAllocator::addResource(const std::shared_ptr<ResourceProxy>& proxy,
                                    ResourceUsage usage) {
  if (proxy) {
    record(proxy, usage);
  }
}

size_t ResourceAllocator::record(const std::shared_ptr<ResourceProxy>& proxy, ResourceUsage usage) {
  auto [it, inserted] = indices.try_emplace(proxy.get(), plan.intervals.size());
  if (inserted) {
    plan.intervals.push_back(
        {proxy, taskIndex, taskIndex, 1, false, usage == ResourceUsage::MayEscape});
  } else {
    auto& interval = plan.intervals[it->second];
    ++interval.references;
    recordUse(interval, usage);
  }
  return it->second;
}

void ResourceAllocator::recordUse(Interval& interval, ResourceUsage usage) const {
  // The first task may use the same proxy as both an input and an output.
  if (interval.start == taskIndex) {
    interval.multipleFirstUses = true;
  }
  // A later task can expose storage first used by an earlier task.
  interval.mayEscape |= usage == ResourceUsage::MayEscape;
  interval.end = taskIndex;
}

bool ResourceAllocator::Assign(Plan plan) {
  // A caller can retain the composite without taking a direct reference to its children.
  for (const auto& member : plan.members) {
    if (member.owner.use_count() != member.references) {
      plan.intervals[member.intervalIndex].mayEscape = true;
    }
  }
  struct Slot {
    std::shared_ptr<Resource> resource;
    size_t end = 0;

    bool operator<(const Slot& other) const {
      return end > other.end;
    }
  };
  using Pool = std::priority_queue<Slot>;
  using Pools = std::unordered_map<ScratchKey, Pool, ResourceKeyHasher>;
  std::unordered_map<uint32_t, Pools> poolsByView;
  for (const auto& interval : plan.intervals) {
    // Uploads have already run and released their references. Preserve their contents even
    // after a failed upload, where a proxy may still have no backing resource.
    if (interval.start < plan.firstRenderTaskIndex) {
      continue;
    }
    // Check ownership before lock() adds another strong reference.
    bool canShare = !interval.mayEscape && !interval.multipleFirstUses &&
                    interval.proxy.use_count() == interval.references;
    auto proxy = interval.proxy.lock();
    if (!proxy) {
      continue;
    }
    auto key = proxy->getScratchKey();
    if (key.empty()) {
      continue;
    }
    auto pool = canShare ? &poolsByView[proxy->getScratchViewKey()][std::move(key)] : nullptr;
    std::shared_ptr<Resource> resource;
    // Strict inequality keeps all resources used by one task distinct.
    if (pool && !pool->empty() && pool->top().end < interval.start) {
      resource = pool->top().resource;
      pool->pop();
    } else {
      resource = proxy->instantiate();
      if (!resource) {
        return false;
      }
    }
    proxy->assignResource(resource);
    if (pool) {
      pool->push({std::move(resource), interval.end});
    }
  }
  return true;
}
}  // namespace tgfx
