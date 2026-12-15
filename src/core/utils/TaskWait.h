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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include "tgfx/core/Task.h"

namespace tgfx {
/**
 * Waits for an executing task with one fixed deadline. The clock and condition can be substituted
 * to exercise wakeups and timeouts without relying on thread scheduling.
 */
template <typename Condition, typename Clock>
bool WaitForTaskWithTimeout(std::unique_lock<std::mutex>& lock,
                            const std::atomic<TaskStatus>& status, Condition& condition,
                            const Clock& clock, uint64_t timeout) {
  auto now = clock.now();
  auto maxDeadline = decltype(now)::max();
  auto maxTimeout =
      std::chrono::duration_cast<std::chrono::milliseconds>(maxDeadline - now).count();
  auto deadline = timeout >= static_cast<uint64_t>(maxTimeout)
                      ? maxDeadline
                      : now + std::chrono::milliseconds(timeout);
  while (status.load(std::memory_order_acquire) == TaskStatus::Executing) {
    if (condition.wait_until(lock, deadline) == std::cv_status::timeout) {
      return status.load(std::memory_order_acquire) != TaskStatus::Executing;
    }
  }
  return true;
}
}  // namespace tgfx
