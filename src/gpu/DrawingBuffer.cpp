/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "DrawingBuffer.h"
#include <algorithm>
#include <utility>
#include "core/utils/UniqueID.h"
#include "gpu/GlobalCache.h"
#include "gpu/ResourceAllocator.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
// We set the maxBlockSize to 2MB because allocating blocks that are too large can cause memory
// fragmentation and slow down allocation. It may also increase the application's memory usage due
// to pre-allocation optimizations on some platforms.
DrawingBuffer::DrawingBuffer(Context* context)
    : context(context), _uniqueID(UniqueID::Next()), drawingAllocator(1 << 14, 1 << 21),
      vertexAllocator(1 << 14, 1 << 21), instanceAllocator(1 << 14, 1 << 21) {
  DEBUG_ASSERT(context != nullptr);
}

void DrawingBuffer::prepareResources(ResourceAllocator* resources) {
  // Preparation and execution must observe the same upload order.
  for (const auto& task : resourceTasks) {
    resources->prepareTask(task);
  }
  for (const auto& task : atlasTasks) {
    resources->prepareTask(task);
  }
  resources->beginRenderTasks();
  for (const auto& task : renderTasks) {
    resources->prepareTask(task);
  }
}

std::shared_ptr<CommandEncoder> DrawingBuffer::prepareEncoding() {
  DEBUG_ASSERT(!empty());
  ResourceAllocator resources(resourceTasks.size() + atlasTasks.size() + renderTasks.size());
  prepareResources(&resources);
  // Release all upload references before checking ownership in assign().
  for (auto& task : resourceTasks) {
    task->execute(context);
    task = nullptr;
  }
  for (auto& task : atlasTasks) {
    task->execute(context);
    task = nullptr;
  }
  resources.assign();
  return context->gpu()->createCommandEncoder();
}

std::shared_ptr<CommandBuffer> DrawingBuffer::encode(std::shared_ptr<CommandEncoder> encoder) {
  DEBUG_ASSERT(encoder != nullptr);
  for (auto& task : renderTasks) {
#if DEBUG
    auto previous = std::exchange(ResourceProxy::encodingTask, task.get());
#endif
    task->execute(encoder.get());
#if DEBUG
    ResourceProxy::encodingTask = previous;
#endif
  }
  vertexMaxValueTracker.addValue(vertexAllocator.size());
  instanceMaxValueTracker.addValue(instanceAllocator.size());
  drawingMaxValueTracker.addValue(drawingAllocator.size());
  auto commandBuffer = encoder->finish();
  context->globalCache()->resetUniformBuffer();
  return commandBuffer;
}

void DrawingBuffer::completeSubmission(bool submitted) {
  // Outputs prepared while recording, such as a readback buffer, must not become visible to their
  // owners unless this batch was actually submitted.
  for (auto& task : renderTasks) {
    if (task) {
      task->onSubmitted(submitted);
      task = nullptr;
    }
  }
}

void DrawingBuffer::attachFrameUsages(Context* context) {
  for (auto& proxy : windowUsages) {
    proxy->onAttachSubmission(context);
  }
}

void DrawingBuffer::schedulePresents(Context* context) {
  for (auto& proxy : presentables) {
    proxy->onSchedulePresentation(context);
  }
}

void DrawingBuffer::deliverFrames(Context* context, bool presented) {
  for (auto& proxy : presentables) {
    if (presented) {
      proxy->onPresentFrame(context);
    } else {
      proxy->onDiscardFrame(context);
    }
  }
  if (!presented) {
    for (auto& proxy : windowUsages) {
      if (std::find(presentables.begin(), presentables.end(), proxy) == presentables.end()) {
        proxy->onDiscardFrame(context);
      }
    }
  }
  presentables.clear();
  windowUsages.clear();
}

bool DrawingBuffer::empty() const {
  // Frame usages always come with a task; a pending presentation alone keeps the batch.
  return resourceTasks.empty() && renderTasks.empty() && atlasTasks.empty() && presentables.empty();
}

void DrawingBuffer::reset() {
  renderTasks.clear();
  resourceTasks.clear();
  atlasTasks.clear();
  windowUsages.clear();
  presentables.clear();
  vertexAllocator.clear(vertexMaxValueTracker.getMaxValue());
  instanceAllocator.clear(instanceMaxValueTracker.getMaxValue());
  drawingAllocator.clear(drawingMaxValueTracker.getMaxValue());
  _generation++;
}

}  // namespace tgfx
