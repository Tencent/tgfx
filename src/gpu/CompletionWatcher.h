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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include "tgfx/gpu/Recording.h"

namespace tgfx {

/**
 * Delivers GPU completion callbacks on a dedicated thread. Wait functions run serially in
 * submission order and must return when stopping is set, or after a bounded timeout so stopAndJoin
 * can terminate promptly.
 */
class CompletionWatcher {
 public:
  /**
   * Blocks until the submission reaches a terminal state and fills result. Returns false when the
   * wait was interrupted by stopAndJoin.
   */
  using WaitFunction = std::function<bool(RecordingCompletionResult& result)>;

  CompletionWatcher() = default;

  ~CompletionWatcher() {
    stopAndJoin();
  }

  CompletionWatcher(const CompletionWatcher&) = delete;
  CompletionWatcher& operator=(const CompletionWatcher&) = delete;

  /**
   * Queues a completion to be delivered after its wait function returns true. Starts the worker on
   * the first call.
   */
  void enqueue(WaitFunction wait, RecordingCompletion completion) {
    std::lock_guard<std::mutex> lock(mutex);
    if (stopping) {
      return;
    }
    tasks.push_back({std::move(wait), std::move(completion)});
    if (!thread.joinable()) {
      thread = std::thread(&CompletionWatcher::run, this);
    }
    condition.notify_one();
  }

  /**
   * Stops the worker and drops callbacks that have not run yet. Must be called before the native
   * objects captured by the pending wait functions are destroyed.
   */
  void stopAndJoin() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (stopping) {
        return;
      }
      stopping = true;
      tasks.clear();
    }
    condition.notify_all();
    if (thread.joinable()) {
      thread.join();
    }
  }

  /**
   * Returns true once stopAndJoin has started. Wait functions should check this between bounded
   * waits and return false to let the worker exit.
   */
  bool isStopping() const {
    return stopping.load(std::memory_order_acquire);
  }

 private:
  struct Task {
    WaitFunction wait;
    RecordingCompletion completion;
  };

  void run() {
    while (true) {
      Task task;
      {
        std::unique_lock<std::mutex> lock(mutex);
        condition.wait(lock, [this] { return stopping || !tasks.empty(); });
        if (stopping) {
          return;
        }
        task = std::move(tasks.front());
        tasks.pop_front();
      }
      RecordingCompletionResult result = {};
      if (!task.wait(result) || stopping.load(std::memory_order_acquire)) {
        return;
      }
      if (task.completion) {
        task.completion(std::move(result));
      }
    }
  }

  mutable std::mutex mutex;
  std::condition_variable condition;
  std::deque<Task> tasks;
  std::atomic<bool> stopping{false};
  std::thread thread;
};

}  // namespace tgfx
