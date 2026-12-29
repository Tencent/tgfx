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
void ResourceAllocator::acquire(const std::shared_ptr<ResourceProxy>& proxy, ResourceUsage usage) {
  if (!proxy) {
    return;
  }
  auto [it, inserted] = indices.try_emplace(proxy.get(), intervals.size());
  if (inserted) {
    intervals.push_back({proxy, taskIndex, taskIndex});
    // Keep the full upload timeline but skip ownership tracking for ineligible resources.
    intervals.back().mayEscape = !proxy->batchViewKey();
  }
  auto& interval = intervals[it->second];
  // A first use as both source and destination may depend on existing contents.
  interval.multipleFirstUses |= !inserted && interval.start == taskIndex;
  interval.end = taskIndex;
  interval.mayEscape |=
      usage == ResourceUsage::MayEscape || owner.usage == ResourceUsage::MayEscape;
#if DEBUG
  interval.tasks.push_back(currentTask);
#endif
  if (interval.mayEscape || owner.proxy.expired()) {
    ++interval.references;
  } else {
    interval.addOwner(owner.proxy);
  }
}

void ResourceAllocator::Interval::addOwner(const std::weak_ptr<void>& owner) {
  // A render target can expose its own texture interface or forward another proxy.
  if (!owner.owner_before(proxy) && !proxy.owner_before(owner)) {
    ++references;
    return;
  }
  // Identify a dependency by its owner and child control blocks. Caller stack addresses
  // can be reused between prepare() calls.
  for (auto& composite : composites) {
    if (!owner.owner_before(composite.owner) && !composite.owner.owner_before(owner)) {
      ++composite.uses;
      return;
    }
  }
  composites.push_back({owner});
  ++references;
}

bool ResourceAllocator::Interval::canShare() const {
  // Check ownership before lock() adds another strong reference.
  if (mayEscape || multipleFirstUses || proxy.use_count() != references) {
    return false;
  }
  for (const auto& composite : composites) {
    if (composite.owner.use_count() != composite.uses) {
      return false;
    }
  }
  return true;
}

void ResourceAllocator::assign() {
  struct Slot {
    std::shared_ptr<ResourceProxy::PendingAllocation> allocation;
    size_t end = 0;

    // Keep the earliest ending slot at the top of the priority queue.
    bool operator<(const Slot& other) const {
      return end > other.end;
    }
  };
  using Pool = std::priority_queue<Slot>;
  using Pools = std::unordered_map<ScratchKey, Pool, ResourceKeyHasher>;
  std::unordered_map<uint32_t, Pools> poolsByView;
  for (auto& interval : intervals) {
    // Uploads have already run and released their references. Preserve their contents even
    // after a failed upload, where a proxy may still have no backing resource.
    if (interval.start < firstRenderTaskIndex || !interval.canShare()) {
      continue;
    }
    auto proxy = interval.proxy.lock();
    if (!proxy) {
      continue;
    }
    auto view = proxy->batchViewKey();
    if (!view) {
      continue;
    }
    auto key = proxy->onGetScratchKey();
    if (key.empty()) {
      continue;
    }
#if DEBUG
    proxy->preparedTasks = std::move(interval.tasks);
#endif
    auto& pool = poolsByView[*view][std::move(key)];
    // Strict inequality keeps all resources used by one task distinct.
    if (!pool.empty() && pool.top().end < interval.start) {
      proxy->pendingAllocation = pool.top().allocation;
      pool.pop();
    } else {
      proxy->pendingAllocation = std::make_shared<ResourceProxy::PendingAllocation>();
    }
    pool.push({proxy->pendingAllocation, interval.end});
  }
}
}  // namespace tgfx
