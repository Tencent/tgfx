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
class DrawingBuffer;
class ResourceProxy;

/**
 * Tracks closed resource lifetimes in execution order. The plan only holds weak references, so
 * submitting an earlier recording or dropping a snapshot can release a proxy before assignment.
 */
class ResourceAllocator {
 private:
  friend class DrawingBuffer;
  template <typename T>
  friend class ResourceSlot;

  // Report each retained proxy once per task reference, without instantiating it.
  void addResource(const std::shared_ptr<ResourceProxy>& proxy, bool mayEscape = false);

  struct Interval {
    std::weak_ptr<ResourceProxy> proxy;
    size_t start = 0;
    size_t end = 0;
    long references = 0;
    bool sharedFirstUse = false;
    bool mayEscape = false;
  };

  struct Plan {
    std::vector<Interval> intervals = {};
    size_t firstRenderTask = 0;
  };

  explicit ResourceAllocator(Plan& plan) : plan(plan) {
  }
  ResourceAllocator(const ResourceAllocator&) = delete;
  ResourceAllocator& operator=(const ResourceAllocator&) = delete;

  template <typename Task>
  void gatherTask(const Task& task) {
    task->gatherResources(this);
    ++taskIndex;
  }

  static bool Assign(Plan plan);

  Plan& plan;
  size_t taskIndex = 0;
  std::unordered_map<const ResourceProxy*, size_t> indices = {};
};
}  // namespace tgfx
