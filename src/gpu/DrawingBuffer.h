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

#pragma once

#include <memory>
#include <vector>
#include "core/utils/BlockAllocator.h"
#include "core/utils/SlidingWindowTracker.h"
#include "gpu/tasks/AtlasUploadTask.h"
#include "gpu/tasks/RenderTask.h"
#include "gpu/tasks/ResourceTask.h"

namespace tgfx {

class RenderTargetProxy;
class Window;

class DrawingBuffer {
 public:
  explicit DrawingBuffer(Context* context);

  /**
   * Returns true if there are no tasks or window presentations in the drawing buffer.
   */
  bool empty() const;

  // Only the Recording may retain windows. A buffer owned by Context would keep its Device alive.
  std::vector<std::shared_ptr<Window>> retainWindows() const;

  /**
   * Resets the drawing buffer to be empty.
   */
  void reset();

  /**
   * Returns the unique ID of this drawing buffer.
   */
  uint32_t uniqueID() const {
    return _uniqueID;
  }

  /**
   * Returns the current generation number of this drawing buffer.
   */
  uint64_t generation() const {
    return _generation;
  }

  /**
   * Runs resource and atlas tasks before creating the command encoder so queued uploads can be
   * ordered before rendering. Returns nullptr if the encoder could not be created.
   */
  std::shared_ptr<CommandEncoder> prepareEncoding();

  /**
   * Encodes all pending render tasks with the non-null encoder from prepareEncoding(). Returns
   * nullptr if the encoder fails to finish. The tasks stay alive until completeSubmission().
   */
  std::shared_ptr<CommandBuffer> encode(std::shared_ptr<CommandEncoder> encoder);

  /**
   * Publishes or discards outputs prepared by render tasks after the batch submission result is
   * known, then releases the tasks.
   */
  void completeSubmission(bool submitted);

  /**
   * Attaches the frame acquisition waits of the window frames this batch uses. Called right
   * before the command buffer is submitted.
   */
  void attachFrameUsages(Context* context);

  /**
   * Schedules this batch's window presentations. Called right before the command buffer is
   * submitted.
   */
  void schedulePresents(Context* context);

  /**
   * Presents the batch's scheduled frames if its outputs are usable. Otherwise discards every
   * window frame the batch used or attempted to present.
   */
  void deliverFrames(Context* context, bool presented);

 private:
  // Window frames this batch draws into or copies from.
  std::vector<std::shared_ptr<RenderTargetProxy>> windowUsages = {};

  // Window targets this batch presents, kept alive until the buffer is submitted.
  std::vector<std::shared_ptr<RenderTargetProxy>> presentables = {};

  Context* context = nullptr;
  uint32_t _uniqueID = 0;
  uint64_t _generation = 0;
  BlockAllocator drawingAllocator = {};
  SlidingWindowTracker drawingMaxValueTracker = {10};
  BlockAllocator vertexAllocator = {};
  SlidingWindowTracker vertexMaxValueTracker = {10};
  BlockAllocator instanceAllocator = {};
  SlidingWindowTracker instanceMaxValueTracker = {10};
  std::vector<PlacementPtr<ResourceTask>> resourceTasks = {};
  std::vector<PlacementPtr<RenderTask>> renderTasks = {};
  std::vector<PlacementPtr<AtlasUploadTask>> atlasTasks = {};

  friend class DrawingManager;
};
}  // namespace tgfx
