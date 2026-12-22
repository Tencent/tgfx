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
#include "layers/displaylist/render/BackgroundHelper.h"
#include "layers/displaylist/render/DisplayListRenderer.h"
#include "layers/displaylist/render/tile/TileFrameBudget.h"
#include "layers/displaylist/render/tile/TileStorage.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
struct CrossPassCache;
class DrawTask;
struct RenderBudget;

class DisplayListTiledRenderer : public DisplayListRenderer {
 public:
  RenderMode renderMode() const override {
    return RenderMode::Tiled;
  }

  explicit DisplayListTiledRenderer(const TileRenderOptions* options);

  bool hasPendingWork() const override;

  bool hasCachedContent() const {
    return storage.hasCachedContent();
  }

  int treeLevelCount() const {
    return storage.treeLevelCount();
  }

  int maxTreeLevel() const;

  int fallbackLevelCount() const;

 private:
  std::vector<Rect> onRender(Surface* surface, bool autoClear,
                             const std::vector<Rect>& dirtyRegions) override;

  void handleOptionChanges();

  void resetCaches();

  std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>> captureTasksByScale(
      Surface* surface, const std::vector<DrawTask>& tileTasks, bool skipOptional) const;

  std::unique_ptr<CrossPassCache> captureOptionalTaskGroup(
      Surface* surface, const std::vector<DrawTask>& tileTasks, const std::vector<size_t>& order,
      size_t orderIndex, float rasterScale, const TileFrameBudget& budget,
      const std::vector<BackgroundFootprint>& frameFootprints, size_t* groupEnd) const;

  void replayPendingTasks(const Surface* surface, float zoomScale,
                          std::vector<DrawTask>* tileTasks);

  std::vector<Rect> drawTileTasks(
      const std::vector<DrawTask>& tileTasks, Surface* surface, float zoomScale,
      TileFrameBudget& budget, const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures,
      std::vector<DrawTask>* droppedTasks, bool hasBackgroundStyle,
      const std::vector<BackgroundFootprint>& footprints);

  bool getScreenTileRange(const Surface* surface, float zoomScale, Rect* renderRect, int* startX,
                          int* startY, int* endX, int* endY) const;

  std::vector<DrawTask> assembleScreenTasks(const Surface* surface,
                                            std::vector<Rect>* skippedRects);

  std::vector<DrawTask> invalidateTiles(const std::vector<Rect>& dirtyRegions,
                                        const std::vector<Rect>& dirtyRects,
                                        const Rect& viewportRect);

  void invalidateCachedTiles(const std::vector<Rect>& dirtyRegions,
                             const std::vector<Rect>& dirtyRects, const Rect& viewportRect,
                             std::vector<DrawTask>* tileTasks);

  void invalidateBlankTiles(const std::vector<Rect>& dirtyRegions);

  void recycleCurrentTileTasks(const std::vector<DrawTask>& tileTasks);

  void recycleBlankTiles(const DrawTask& task);

  std::vector<DrawTask> collectScreenTasks(const Surface* surface,
                                           const std::vector<Rect>& dirtyRects,
                                           std::vector<DrawTask>* tileTasks,
                                           std::vector<Rect>* skippedRects);

  bool drawTileTask(const DrawTask& task, CrossPassCache* crossPassCache,
                    RenderBudget* renderBudget, bool* borrowedCache) const;

  void drawScreenTasks(std::vector<DrawTask> screenTasks, std::vector<Rect> skippedRects,
                       Surface* surface, bool autoClear) const;

  void updateMousePosition();

  TileStorage storage;
  bool needsMoreFrames = false;
  int64_t lastZoomScaleInt = 1000;
  Point lastContentOffset = {};
  Point mousePosition = {};
  // Tiles drawn with subtree caches borrowed after the budget ran out; they are redrawn exactly
  // next frame while the screen keeps showing the borrowed result.
  struct ReplayTask {
    std::shared_ptr<Tile> tile = nullptr;
    float rasterScale = 0.0f;
  };
  std::vector<ReplayTask> pendingReplayTasks = {};
  TileBudgetState budgetState;
  int lastZoomScalePrecision = 1000;
  Color lastBackgroundColor = Color::Transparent();
  int lastTileSize = 256;
  TileUpdateMode lastTileUpdateMode = TileUpdateMode::Immediate;
  int lastMaxTileCount = 0;
};
}  // namespace tgfx
