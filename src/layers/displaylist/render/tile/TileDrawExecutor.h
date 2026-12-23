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

#include <memory>
#include <utility>
#include <vector>
#include "layers/displaylist/render/tile/TileFrameBudget.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
struct BackgroundFootprint;
struct CrossPassCache;
class DisplayListRenderer;
class DrawTask;
struct RenderBudget;
class Surface;
class Tile;
class TileStorage;

/**
 * Draws the tile tasks of a frame and tracks the work deferred to later frames.
 */
class TileDrawExecutor {
 public:
  TileDrawExecutor(const DisplayListRenderer* renderer, TileStorage* storage);

  // Returns true if tasks deferred to the next frame are still waiting to be replayed.
  bool hasPendingReplayTasks() const {
    return !pendingReplayTasks.empty();
  }

  // Returns the cross-frame budget state used to start a frame budget before captures run.
  TileBudgetState* budgetState() {
    return &budgetHistory;
  }

  // Clears deferred replay tasks and accumulated budget state.
  void reset();

  // Queues the deferred replay tasks into the frame's raster tasks.
  void replayPendingTasks(const Surface* surface, float zoomScale,
                          std::vector<DrawTask>* tileTasks);

  // Rasterizes the admitted tile tasks and returns the dirty rectangles they redrew.
  std::vector<Rect> drawTileTasks(
      const std::vector<DrawTask>& tileTasks, Surface* surface, float zoomScale,
      TileFrameBudget& frameBudget,
      const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures,
      std::vector<DrawTask>* droppedTasks, bool hasBackgroundStyle,
      const std::vector<BackgroundFootprint>& footprints);

  // Draws the screen tasks and fills uncovered areas with the background color.
  void drawScreenTasks(std::vector<DrawTask> screenTasks, std::vector<Rect> skippedRects,
                       Surface* surface, bool autoClear) const;

 private:
  bool drawTileTask(const DrawTask& task, CrossPassCache* crossPassCache,
                    RenderBudget* renderBudget, bool* borrowedCache) const;

  CrossPassCache* resolveTaskCapture(
      const DrawTask& task, Surface* surface, size_t orderIndex, bool budgetEnabled,
      bool hasBackgroundStyle, const std::vector<DrawTask>& tileTasks,
      const std::vector<size_t>& order,
      const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures,
      TileFrameBudget& frameBudget, const std::vector<BackgroundFootprint>& frameFootprints,
      std::unique_ptr<CrossPassCache>* optionalCapture, float* optionalCaptureScale,
      size_t* optionalCaptureEnd) const;

  void queueReplayTask(const std::shared_ptr<Tile>& tile, float rasterScale);

  const DisplayListRenderer* renderer = nullptr;
  TileStorage* storage = nullptr;
  // Tiles drawn with subtree caches borrowed after the budget ran out; they are redrawn exactly
  // next frame while the screen keeps showing the borrowed result.
  struct ReplayTask {
    std::shared_ptr<Tile> tile = nullptr;
    float rasterScale = 0.0f;
  };
  std::vector<ReplayTask> pendingReplayTasks = {};
  TileBudgetState budgetHistory;
};
}  // namespace tgfx
