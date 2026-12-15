/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
#include "base/TGFXTest.h"
#include "core/utils/BlockAllocator.h"
#include "core/utils/TaskGroup.h"
#include "core/utils/TaskWait.h"
#include "core/utils/UniqueID.h"
#include "gpu/RectsVertexProvider.h"
#include "gpu/resources/Resource.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Task.h"
#include "utils/TestUtils.h"

namespace tgfx {

// ==================== Task Tests ====================

TGFX_TEST(ResourceTest, TaskRelease) {
  Task::ReleaseThreads();
  TGFX_PRIVATE_ACCESS(auto group = TaskGroup::GetInstance();
                      EXPECT_EQ(group->pool.threadHandles.size_approx(), 0u);
                      EXPECT_EQ(group->pool.waitingThreads, 0u);
                      EXPECT_EQ(group->pool.liveThreads, 0u); for (auto& queue
                                                                   : group->pool.priorityQueues) {
                        std::shared_ptr<Task> task = nullptr;
                        queue.try_dequeue(task);
                        EXPECT_EQ(task, nullptr);
                      })
}

#ifdef TGFX_USE_THREADS
TGFX_TEST_PRIVATE(ResourceTest, TaskClosingDropsQueue) {
  Task::ReleaseThreads();
  Task::SetMaxThreadCount(2);
  std::atomic<int> started{0};
  auto blockTask = [&started] {
    ++started;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
  };
  Task::Run(blockTask);
  Task::Run(blockTask);
  while (started.load() < 2) {
  }
  std::atomic<int> completed{0};
  for (int i = 0; i < 10; ++i) {
    Task::Run([&completed] { completed.fetch_add(1); });
  }
  // exit=true closes the pool immediately: busy workers finish their current task, queued ones
  // are dropped, and no new task is claimed afterwards.
  TGFX_PRIVATE_ACCESS(TaskGroup::GetInstance()->releaseThreads(true);)
  TGFX_PRIVATE_ACCESS(auto group = TaskGroup::GetInstance(); EXPECT_EQ(group->pool.liveThreads, 0u);
                      for (auto& queue
                           : group->pool.priorityQueues) {
                        std::shared_ptr<Task> task = nullptr;
                        queue.try_dequeue(task);
                        EXPECT_EQ(task, nullptr);
                      })
  EXPECT_LT(completed.load(), 10);
  // Draining release reopens the pool so subsequent submissions run again.
  Task::ReleaseThreads();
  Task::Run([&completed] { completed.fetch_add(1); });
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (completed.load() < 1 && std::chrono::steady_clock::now() < deadline) {
  }
  // Dropped tasks are gone for good; only the one submitted after reopening runs.
  EXPECT_EQ(completed.load(), 1);
  Task::SetMaxThreadCount(0);
}

TGFX_TEST(ResourceTest, MaxThreadCountShrink) {
  Task::ReleaseThreads();
  Task::SetMaxThreadCount(4);
  EXPECT_EQ(Task::MaxThreadCount(), 4u);
  std::atomic<int> started{0};
  std::atomic<int> finished{0};
  std::atomic_bool release{false};
  auto blockTask = [&started, &finished, &release] {
    ++started;
    while (!release.load()) {
    }
    ++finished;
  };
  Task::Run(blockTask);
  // Wait for the first worker thread to start, then submit more tasks. All existing threads are
  // busy with the blocking tasks, so each submission guarantees a new worker thread is created.
  while (started.load() < 1) {
  }
  for (int i = 0; i < 3; ++i) {
    Task::Run(blockTask);
  }
  while (started.load() < 4) {
  }
  release = true;
  while (finished.load() < 4) {
  }
  // Give the threads a moment to become idle before lowering the limit.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  TGFX_PRIVATE_ACCESS(auto group = TaskGroup::GetInstance(); EXPECT_EQ(group->pool.liveThreads, 4u);
                      Task::SetMaxThreadCount(1);
                      for (int i = 0; i < 100 && group->pool.liveThreads > 1u; ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                      } EXPECT_EQ(group->pool.liveThreads, 1u););
  Task::SetMaxThreadCount(0);
}
#endif

class TaskWaitGate final : public Task {
 public:
  explicit TaskWaitGate(std::thread::id submittingThread = {})
      : submittingThread(submittingThread) {
  }

  bool waitUntilStarted() {
    std::unique_lock<std::mutex> lock(mutex);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!started) {
      if (gateCondition.wait_until(lock, deadline) == std::cv_status::timeout) {
        return started;
      }
    }
    return true;
  }

  void release() {
    std::lock_guard<std::mutex> lock(mutex);
    released = true;
    gateCondition.notify_all();
  }

  void onExecute() override {
    // Task::Run can fall back to the submitting thread, which cannot release its own gate.
    if (std::this_thread::get_id() == submittingThread) {
      return;
    }
    std::unique_lock<std::mutex> lock(mutex);
    started = true;
    gateCondition.notify_all();
    while (!released) {
      gateCondition.wait(lock);
    }
  }

 private:
  std::thread::id submittingThread = {};
  std::mutex mutex = {};
  std::condition_variable gateCondition = {};
  bool started = false;
  bool released = false;
};

#ifdef TGFX_USE_THREADS
class TaskWaitGateGuard {
 public:
  explicit TaskWaitGateGuard(std::shared_ptr<TaskWaitGate> gate) : gate(std::move(gate)) {
  }

  ~TaskWaitGateGuard() {
    gate->release();
  }

 private:
  std::shared_ptr<TaskWaitGate> gate = nullptr;
};

class TaskWaitCaller {
 public:
  explicit TaskWaitCaller(std::shared_ptr<Task> task, uint64_t timeout = 0)
      : task(std::move(task)), timeout(timeout) {
  }

  ~TaskWaitCaller() {
    if (thread.joinable()) {
      thread.join();
    }
  }

  void start() {
    thread = std::thread(&TaskWaitCaller::run, this);
  }

  bool waitForResult(uint64_t timeoutMs) {
    std::unique_lock<std::mutex> lock(mutex);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!finished) {
      if (condition.wait_until(lock, deadline) == std::cv_status::timeout) {
        return finished;
      }
    }
    return true;
  }

  bool result() {
    std::lock_guard<std::mutex> lock(mutex);
    return succeeded;
  }

  uint64_t elapsedMs() {
    std::lock_guard<std::mutex> lock(mutex);
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
  }

 private:
  void run() {
    auto start = std::chrono::steady_clock::now();
    auto result = task->wait(timeout);
    auto end = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(mutex);
    succeeded = result;
    elapsed = end - start;
    finished = true;
    condition.notify_all();
  }

  std::shared_ptr<Task> task = nullptr;
  uint64_t timeout = 0;
  std::thread thread = {};
  std::mutex mutex = {};
  std::condition_variable condition = {};
  std::chrono::steady_clock::duration elapsed = {};
  bool succeeded = false;
  bool finished = false;
};

TGFX_TEST(ResourceTest, TaskWaitInlineNotifiesWaiters) {
  auto task = std::make_shared<TaskWaitGate>();
  TaskWaitCaller executor(task);
  TaskWaitCaller first(task, 5000);
  TaskWaitCaller second(task, 5000);
  TaskWaitGateGuard gateGuard(task);
  executor.start();
  ASSERT_TRUE(task->waitUntilStarted());
  first.start();
  second.start();
  EXPECT_FALSE(first.waitForResult(20));
  EXPECT_FALSE(second.waitForResult(20));
  task->release();
  EXPECT_TRUE(executor.waitForResult(2000));
  EXPECT_TRUE(first.waitForResult(2000));
  EXPECT_TRUE(second.waitForResult(2000));
  EXPECT_TRUE(first.result());
  EXPECT_TRUE(second.result());
  EXPECT_EQ(task->status(), TaskStatus::Finished);
}

TGFX_TEST(ResourceTest, TaskWaitTimesOutWhileExecuting) {
  constexpr uint64_t TimeoutMs = 80;
  auto task = std::make_shared<TaskWaitGate>();
  TaskWaitCaller executor(task);
  TaskWaitCaller waiter(task, TimeoutMs);
  TaskWaitGateGuard gateGuard(task);
  executor.start();
  ASSERT_TRUE(task->waitUntilStarted());
  waiter.start();
  ASSERT_TRUE(waiter.waitForResult(5000));
  EXPECT_FALSE(waiter.result());
  EXPECT_GE(waiter.elapsedMs(), TimeoutMs);
  EXPECT_EQ(task->status(), TaskStatus::Executing);
  task->release();
  EXPECT_TRUE(executor.waitForResult(2000));
}
#endif

class ScriptedTaskWait {
 public:
  using TimePoint = std::chrono::steady_clock::time_point;

  ScriptedTaskWait(std::atomic<TaskStatus>& status, bool completes)
      : status(status), completes(completes) {
  }

  TimePoint now() const {
    return currentTime;
  }

  std::cv_status wait_until(std::unique_lock<std::mutex>&, TimePoint deadline) {
    deadlines.push_back(deadline);
    if (deadlines.size() <= 2) {
      currentTime += std::chrono::milliseconds(20);
      return std::cv_status::no_timeout;
    }
    if (deadlines.size() == 3 && !completes) {
      currentTime = deadline;
      return std::cv_status::timeout;
    }
    currentTime += std::chrono::milliseconds(20);
    status.store(TaskStatus::Finished, std::memory_order_release);
    return std::cv_status::no_timeout;
  }

  std::vector<TimePoint> deadlines = {};

 private:
  std::atomic<TaskStatus>& status;
  bool completes = false;
  TimePoint currentTime{std::chrono::seconds(1)};
};

TGFX_TEST(ResourceTest, TaskWaitIgnoresNotifications) {
  std::mutex mutex = {};
  std::unique_lock<std::mutex> lock(mutex);
  std::atomic<TaskStatus> status{TaskStatus::Executing};
  ScriptedTaskWait wait(status, true);
  EXPECT_TRUE(WaitForTaskWithTimeout(lock, status, wait, wait, 80));
  EXPECT_EQ(wait.deadlines.size(), 3u);
  EXPECT_EQ(status.load(), TaskStatus::Finished);
}

TGFX_TEST(ResourceTest, TaskWaitTimeoutUsesFixedDeadline) {
  std::mutex mutex = {};
  std::unique_lock<std::mutex> lock(mutex);
  std::atomic<TaskStatus> status{TaskStatus::Executing};
  ScriptedTaskWait wait(status, false);
  auto deadline = wait.now() + std::chrono::milliseconds(80);
  EXPECT_FALSE(WaitForTaskWithTimeout(lock, status, wait, wait, 80));
  const std::vector<ScriptedTaskWait::TimePoint> expectedDeadlines(3, deadline);
  EXPECT_EQ(wait.deadlines, expectedDeadlines);
  EXPECT_EQ(status.load(), TaskStatus::Executing);
}

TGFX_TEST(ResourceTest, TaskWaitQueuedAndCanceled) {
  auto queued = std::make_shared<TaskWaitGate>();
  queued->release();
  EXPECT_TRUE(queued->wait(1));
  EXPECT_EQ(queued->status(), TaskStatus::Finished);
  auto canceled = std::make_shared<TaskWaitGate>();
  canceled->cancel();
  EXPECT_TRUE(canceled->wait());
  EXPECT_EQ(canceled->status(), TaskStatus::Canceled);
}

#ifdef TGFX_USE_THREADS
TGFX_TEST(ResourceTest, TaskWaitWorkerCompletion) {
  auto task = std::make_shared<TaskWaitGate>(std::this_thread::get_id());
  TaskWaitCaller waiter(task, 5000);
  TaskWaitGateGuard gateGuard(task);
  Task::Run(task);
  ASSERT_NE(task->status(), TaskStatus::Finished) << "Task::Run executed on the submitting thread";
  ASSERT_TRUE(task->waitUntilStarted());
  waiter.start();
  EXPECT_FALSE(waiter.waitForResult(20));
  task->release();
  ASSERT_TRUE(waiter.waitForResult(2000));
  ASSERT_TRUE(waiter.result());
  EXPECT_TRUE(task->wait(std::numeric_limits<uint64_t>::max()));
}
#endif

// ==================== Resource Cache Tests ====================

class TestResource : public Resource {
 public:
  static std::shared_ptr<const TestResource> Make(Context* context, uint32_t id) {
    static const uint32_t TestResourceType = UniqueID::Next();
    BytesKey bytesKey = {};
    bytesKey.write(TestResourceType);
    bytesKey.write(id);
    return Resource::AddToCache(context, new TestResource(), bytesKey);
  }

  size_t memoryUsage() const override {
    return 1;
  }
};

TGFX_TEST(ResourceTest, MultiThreadRecycling) {
  auto device = DevicePool::Make();
  ASSERT_TRUE(device != nullptr);
  auto subTasks = std::make_shared<std::vector<std::shared_ptr<Task>>>();
  auto task = tgfx::Task::Run([device, subTasks] {
    for (uint32_t i = 0; i < 100; ++i) {
      auto context = device->lockContext();
      ASSERT_TRUE(context != nullptr);
      auto resource = TestResource::Make(context, i);
      context->flushAndSubmit();
      context->resourceCache()->purgeUntilMemoryTo(0);
      device->unlock();
      subTasks->push_back(tgfx::Task::Run([resource, device] {
        // Keep the resource and its device alive until this task runs; the casts silence the
        // nodiscard warnings of newer libc++ versions.
        (void)resource.get();
        (void)device.get();
      }));
    }
  });
  EXPECT_TRUE(task->wait());
  for (const auto& subTask : *subTasks) {
    EXPECT_TRUE(subTask->wait());
  }
};

#ifdef TGFX_USE_THREADS
TGFX_TEST(ResourceTest, BlockAllocatorRefCount) {
  BlockAllocator blockAllocator;
  // make sure vertices expire after task is done
  float* vertices = nullptr;
  {
    auto vertexProvider =
        RectsVertexProvider::MakeFrom(&blockAllocator, Rect::MakeWH(100, 100), AAType::Coverage);
    vertices = new float[vertexProvider->vertexCount()];
    auto task = std::make_shared<VertexProviderTask>(std::move(vertexProvider), vertices);
    Task::Run(task);
  }
  blockAllocator.clear();
  delete[] vertices;
}
#endif

}  // namespace tgfx
