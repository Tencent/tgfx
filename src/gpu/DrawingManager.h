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

#pragma once

#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>
#include "gpu/DrawingBuffer.h"
#include "gpu/OpsCompositor.h"
#include "gpu/tasks/AtlasUploadTask.h"
#include "gpu/tasks/OpsRenderTask.h"
#include "gpu/tasks/RenderTask.h"
#include "gpu/tasks/ResourceTask.h"

namespace tgfx {
struct RuntimeInputTexture;

class DrawingManager {
 public:
  explicit DrawingManager(Context* context);

  /**
   * Returns a mark of the draws started so far. DisplayList takes one before drawing a tile and
   * passes it to hasDrawnSince() to tell whether the tile produced any content.
   */
  uint64_t drawMark() const {
    return drawCount;
  }

  /**
   * Returns true if a draw started on this context after the given mark. A draw that ends up
   * producing no pixels still counts, so the answer errs towards "the tile has content".
   */
  bool hasDrawnSince(uint64_t mark) const {
    return drawCount != mark;
  }

  /**
   * Records that this context is about to draw something. RenderContext calls it when a canvas
   * obtains its OpsCompositor, which every draw path goes through except
   * RenderContext::replaceRenderTarget(), which draws into the new target itself and records its
   * own draw.
   */
  void markDrawn() {
    ++drawCount;
  }

  /**
   * Returns how many render tasks recorded so far targeted a different render target than the task
   * before them, which is what makes the GPU change passes when it encodes them. The value only
   * grows, so callers measure a span by subtracting two readings.
   */
  uint32_t renderTargetSwitchCount() const {
    return renderTargetSwitches;
  }

  BlockAllocator* drawingAllocator() {
    return &getDrawingBuffer()->drawingAllocator;
  }

  BlockAllocator* vertexAllocator() {
    return &getDrawingBuffer()->vertexAllocator;
  }

  BlockAllocator* instanceAllocator() {
    return &getDrawingBuffer()->instanceAllocator;
  }

  /**
   * Fills the render target using the provided fragment processor, and automatically resolves the
   * render target. Returns false if the render target or fragment processor is nullptr.
   */
  bool fillRTWithFP(std::shared_ptr<RenderTargetProxy> renderTarget,
                    PlacementPtr<FragmentProcessor> processor, uint32_t renderFlags);

  void addOpsRenderTask(std::shared_ptr<RenderTargetProxy> renderTarget,
                        PlacementArray<DrawOp> drawOps, std::optional<PMColor> clearColor);

  void addRuntimeDrawTask(std::shared_ptr<RenderTargetProxy> renderTarget,
                          std::vector<RuntimeInputTexture> inputs,
                          std::shared_ptr<RuntimeEffect> effect, const Point& offset);

  void addGenerateMipmapsTask(std::shared_ptr<TextureProxy> textureProxy);

  void addRenderTargetCopyTask(std::shared_ptr<RenderTargetProxy> source,
                               std::shared_ptr<TextureProxy> dest, int srcX = 0, int srcY = 0);

  void addTransferPixelsTask(std::shared_ptr<RenderTargetProxy> source, const Rect& srcRect,
                             std::shared_ptr<GPUBufferProxy> dest);

  void addResourceTask(PlacementPtr<ResourceTask> resourceTask);

  void addAtlasCellTask(std::shared_ptr<TextureProxy> textureProxy, const Point& atlasOffset,
                        std::shared_ptr<ImageCodec> codec);

  /**
   * Records that the current batch uses the window frame behind the render target, without
   * requesting its presentation.
   */
  void collectFrameUsage(std::shared_ptr<RenderTargetProxy> renderTarget);

  /**
   * Returns the target for a new Surface of the window: the current target if this batch already
   * uses it, otherwise a newly created one that becomes current.
   */
  std::shared_ptr<RenderTargetProxy> createWindowTarget(std::shared_ptr<Window> window);

  /**
   * Returns the window's current target, or makes renderTarget current if there is none.
   */
  std::shared_ptr<RenderTargetProxy> resolveWindowTarget(
      const std::shared_ptr<Window>& window, std::shared_ptr<RenderTargetProxy> renderTarget);

  /**
   * Returns true if the current batch uses the frame behind the render target.
   */
  bool isFrameUsed(const std::shared_ptr<RenderTargetProxy>& renderTarget) const;

  /**
   * Closes all open compositors drawing into the render target, keeping the recording order of
   * surfaces that share it.
   */
  void closeCompositors(const std::shared_ptr<RenderTargetProxy>& renderTarget);

  /**
   * Requests presenting the window's render target once at the end of the current batch.
   */
  void collectWindow(std::shared_ptr<Window> window,
                     std::shared_ptr<RenderTargetProxy> renderTarget);

  /**
   * Returns true if the current batch presents the render target.
   */
  bool hasPendingPresentation(const std::shared_ptr<RenderTargetProxy>& renderTarget) const;

  /**
   * Flushes all pending drawing operations and returns the DrawingBuffer. Returns nullptr if there
   * are no pending drawing operations. The returned DrawingBuffer will be automatically recycled
   * to the pool after it's no longer referenced.
   */
  std::shared_ptr<DrawingBuffer> flush();

  /**
   * Takes the windows collected by the last flush().
   */
  std::vector<std::shared_ptr<Window>> takePendingWindows() {
    return std::move(pendingWindows);
  }

 private:
  // Only RenderContext obtains a compositor, and it marks every draw it forwards. Keeping this out
  // of the public interface makes that structural: a new drawing path cannot record ops without
  // going through RenderContext::getOpsCompositor() and its mark, which is what tells DisplayList
  // whether a tile produced any content.
  friend class RenderContext;

  /**
   * Creates a compositor for the given render target. RenderContext owns the returned compositor
   * and is the only caller.
   */
  std::shared_ptr<OpsCompositor> addOpsCompositor(std::shared_ptr<RenderTargetProxy> renderTarget,
                                                  uint32_t renderFlags,
                                                  std::optional<PMColor> clearColor = std::nullopt,
                                                  std::shared_ptr<ColorSpace> colorSpace = nullptr);

  struct WindowTarget {
    std::weak_ptr<Window> window;
    std::weak_ptr<RenderTargetProxy> target;
  };

  // The current target of each window, held weakly; expired entries are dropped at flush time.
  std::unordered_map<Window*, WindowTarget> windowTargets = {};

  // Windows presented by the current batch, moved into the Recording at flush time to keep them
  // alive until submission.
  std::vector<std::shared_ptr<Window>> pendingWindows = {};
  Context* context = nullptr;
  std::shared_ptr<DrawingBuffer> currentBuffer = nullptr;
  std::deque<std::shared_ptr<DrawingBuffer>> bufferPool = {};
  std::list<std::shared_ptr<OpsCompositor>> compositors = {};
  std::unordered_map<TextureProxy*, AtlasUploadTask*> atlasTaskMap = {};
  uint64_t drawCount = 0;
  uint32_t renderTargetSwitches = 0;
  const RenderTargetProxy* lastTaskTarget = nullptr;

  void trackRenderTarget(const RenderTargetProxy* target) {
    if (target != lastTaskTarget) {
      ++renderTargetSwitches;
      lastTaskTarget = target;
    }
  }

  DrawingBuffer* getDrawingBuffer() {
    return currentBuffer ? currentBuffer.get() : createDrawingBuffer();
  }

  DrawingBuffer* createDrawingBuffer();

  WindowTarget& windowTargetEntry(const std::shared_ptr<Window>& window);

  friend class OpsCompositor;
};
}  // namespace tgfx
