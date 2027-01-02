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
#include "core/utils/UniqueID.h"
#include "gpu/RectsVertexProvider.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/resources/Resource.h"
#include "gpu/resources/ResourceKey.h"
#include "tgfx/core/BytesKey.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Task.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(ResourceTest, UniqueKeyAppendFailure) {
  auto base = UniqueKey::Make();
  EXPECT_EQ(UniqueKey::Append(base, nullptr, 0), base);
  // A missing payload forces the same copy failure as an allocation failure.
  EXPECT_TRUE(UniqueKey::Append(base, nullptr, 1).empty());
  uint32_t suffix = 1;
  auto variant = UniqueKey::Append(base, &suffix, 1);
  EXPECT_FALSE(variant.empty());
  EXPECT_NE(variant, base);
}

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
  constexpr uint64_t WaitTimeoutUs = 5000 * 1000;
  auto task = std::make_shared<TaskWaitGate>();
  TaskWaitCaller executor(task);
  TaskWaitCaller first(task, WaitTimeoutUs);
  TaskWaitCaller second(task, WaitTimeoutUs);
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

class TaskWaitNotifier {
 public:
  explicit TaskWaitNotifier(Task& task) : task(task) {
  }

  ~TaskWaitNotifier() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      stopped = true;
    }
    condition.notify_one();
    if (thread.joinable()) {
      thread.join();
    }
  }

  bool start() {
    std::unique_lock<std::mutex> lock(mutex);
    thread = std::thread(&TaskWaitNotifier::run, this);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!started) {
      if (condition.wait_until(lock, deadline) == std::cv_status::timeout) {
        return started;
      }
    }
    return true;
  }

 private:
  void run() {
    std::unique_lock<std::mutex> lock(mutex);
    started = true;
    condition.notify_one();
    while (!stopped) {
      TGFX_PRIVATE_ACCESS(task.condition.notify_all();)
      condition.wait_for(lock, std::chrono::milliseconds(1));
    }
  }

  Task& task;
  std::thread thread = {};
  std::mutex mutex = {};
  std::condition_variable condition = {};
  bool started = false;
  bool stopped = false;
};

TGFX_TEST_PRIVATE(ResourceTest, TaskWaitTimeoutUsesFixedDeadline) {
  constexpr uint64_t TimeoutMs = 80;
  constexpr uint64_t TimeoutUs = TimeoutMs * 1000;
  auto task = std::make_shared<TaskWaitGate>();
  TaskWaitCaller executor(task);
  TaskWaitCaller waiter(task, TimeoutUs);
  TaskWaitGateGuard gateGuard(task);
  executor.start();
  ASSERT_TRUE(task->waitUntilStarted());
  {
    TaskWaitNotifier notifier(*task);
    ASSERT_TRUE(notifier.start());
    waiter.start();
    ASSERT_TRUE(waiter.waitForResult(5000));
    EXPECT_FALSE(waiter.result());
    EXPECT_GE(waiter.elapsedMs(), TimeoutMs);
    EXPECT_EQ(task->status(), TaskStatus::Executing);
  }
  task->release();
  EXPECT_TRUE(executor.waitForResult(2000));
}
#endif

TGFX_TEST(ResourceTest, TaskWaitQueuedAndCanceled) {
  auto queued = std::make_shared<TaskWaitGate>();
  queued->release();
  EXPECT_TRUE(queued->wait(1000));
  EXPECT_EQ(queued->status(), TaskStatus::Finished);
  auto canceled = std::make_shared<TaskWaitGate>();
  canceled->cancel();
  EXPECT_TRUE(canceled->wait());
  EXPECT_EQ(canceled->status(), TaskStatus::Canceled);
}

#ifdef TGFX_USE_THREADS
TGFX_TEST(ResourceTest, TaskWaitWorkerCompletion) {
  constexpr uint64_t WaitTimeoutUs = 5000 * 1000;
  auto task = std::make_shared<TaskWaitGate>(std::this_thread::get_id());
  TaskWaitCaller waiter(task, WaitTimeoutUs);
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

/**
 * Destroys an allocator while another thread is releasing its last reference. The use count drops to
 * zero before the deleter runs, so the destructor must wait for the deleter to finish as well.
 */
TGFX_TEST(ResourceTest, BlockAllocatorDestroyedWhileReleasingReference) {
  constexpr int ROUNDS = 100000;
  std::atomic<std::shared_ptr<BlockAllocator>*> pending = nullptr;
  std::atomic_bool finished = false;
  std::thread releaseThread([&]() {
    while (!finished) {
      delete pending.exchange(nullptr);
    }
  });
  for (int i = 0; i < ROUNDS; i++) {
    BlockAllocator allocator;
    EXPECT_NE(allocator.allocate(8), nullptr);
    pending = new std::shared_ptr<BlockAllocator>(allocator.addReference());
    while (pending != nullptr) {
      std::this_thread::yield();
    }
  }
  finished = true;
  releaseThread.join();
}
#endif

class TestCoordTransformFragmentProcessor final : public FragmentProcessor {
 public:
  DEFINE_PROCESSOR_CLASS_ID

  TestCoordTransformFragmentProcessor(const CoordTransform& first, const CoordTransform& second)
      : FragmentProcessor(ClassID()), transforms{first, second} {
    addCoordTransform(&transforms[0]);
    addCoordTransform(&transforms[1]);
  }

  std::string name() const override {
    return "TestCoordTransformFragmentProcessor";
  }

  void emitCode(EmitArgs&) const override {
  }

 private:
  CoordTransform transforms[2];
};

TGFX_TEST(ResourceTest, ProgramKeyCoordTransform) {
  auto perspective = Matrix::I();
  perspective.setAll(1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.001f, 0.0f, 1.0f);
  CoordTransform identity(Matrix::I());
  CoordTransform affine(Matrix::MakeScale(2.0f));
  CoordTransform otherAffine(Matrix::MakeTrans(10.0f, 20.0f));
  CoordTransform perspectiveTransform(perspective);
  CoordTransform strictAffine(Matrix::MakeScale(2.0f), nullptr, SrcRectConstraint::Strict);

  auto keyFor = [](const CoordTransform& first, const CoordTransform& second) {
    TestCoordTransformFragmentProcessor processor(first, second);
    BytesKey key = {};
    processor.computeProcessorKey(nullptr, &key);
    return key;
  };
  EXPECT_EQ(keyFor(affine, identity), keyFor(otherAffine, identity));
  EXPECT_FALSE(keyFor(affine, identity) == keyFor(perspectiveTransform, identity));
  EXPECT_FALSE(keyFor(affine, identity) == keyFor(strictAffine, identity));
  EXPECT_FALSE(keyFor(perspectiveTransform, affine) == keyFor(affine, perspectiveTransform));
}

TGFX_TEST(ResourceTest, EmptyTextureProcessorKey) {
  class EmptyTextureProxy : public TextureProxy {
   public:
    EmptyTextureProxy() : TextureProxy(16, 16, PixelFormat::RGBA_8888) {
    }
  };
  auto proxy = std::make_shared<EmptyTextureProxy>();
  ASSERT_EQ(proxy->getTextureView(), nullptr);
  BlockAllocator allocator;
  auto perspective = Matrix::I();
  perspective.setAll(1, 0, 0, 0, 1, 0, 0.001f, 0, 1);
  // Clamp creates TextureEffect, while Decal creates TiledTextureEffect.
  for (auto mode : {TileMode::Clamp, TileMode::Decal}) {
    auto keyFor = [&](SrcRectConstraint constraint, const Matrix& matrix,
                      FilterMode filter = FilterMode::Linear) {
      SamplingOptions sampling(filter, MipmapMode::None);
      SamplingArgs args(mode, mode, sampling, constraint);
      auto processor = TiledTextureEffect::Make(&allocator, proxy, args, &matrix);
      BytesKey key = {};
      processor->computeProcessorKey(nullptr, &key);
      return key;
    };
    auto fast = keyFor(SrcRectConstraint::Fast, Matrix::I());
    EXPECT_FALSE(fast == keyFor(SrcRectConstraint::Strict, Matrix::I()));
    EXPECT_FALSE(fast == keyFor(SrcRectConstraint::Fast, perspective));
    EXPECT_FALSE(keyFor(SrcRectConstraint::Strict, Matrix::I(), FilterMode::Nearest) ==
                 keyFor(SrcRectConstraint::Strict, Matrix::I(), FilterMode::Linear));
    EXPECT_TRUE(keyFor(SrcRectConstraint::Fast, Matrix::I(), FilterMode::Nearest) ==
                keyFor(SrcRectConstraint::Fast, Matrix::I(), FilterMode::Linear));
  }
}

}  // namespace tgfx
