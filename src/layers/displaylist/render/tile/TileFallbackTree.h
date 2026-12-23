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
#include <unordered_set>
#include <utility>
#include <vector>
#include "layers/TilePool.h"
#include "layers/displaylist/render/tile/TileStorage.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class DrawTask;
class Surface;

/**
 * The tree tiles of one level inside the viewport. The references also keep the pool from evicting
 * these tiles while the current frame is being assembled.
 */
struct TreeLevelCoverage {
  int level = 0;
  float rasterScale = 1.0f;
  float zoomToRaster = 1.0f;
  int startX = 0;
  int startY = 0;
  int countX = 0;
  int countY = 0;
  std::vector<std::shared_ptr<Tile>> tiles = {};
  std::vector<bool> blanks = {};

  size_t indexOf(int tileX, int tileY) const {
    return static_cast<size_t>((tileY - startY) * countX + tileX - startX);
  }

  std::shared_ptr<Tile>& tileAt(int tileX, int tileY) {
    return tiles[indexOf(tileX, tileY)];
  }

  bool isBlank(int tileX, int tileY) const {
    return blanks[indexOf(tileX, tileY)];
  }

  bool isCovered(int tileX, int tileY) const {
    auto index = indexOf(tileX, tileY);
    return tiles[index] != nullptr || blanks[index];
  }

  // Returns the rectangle in this level's rasterization cells.
  Rect toRaster(const Rect& zoomRect) const {
    auto rect = zoomRect;
    rect.scale(zoomToRaster, zoomToRaster);
    return rect;
  }
};

// One fallback scale together with the keys of the drawn tiles of the pool at that scale that
// reach the viewport. The tiles are stored as keys because holding the tiles themselves would keep
// the pool from evicting them to make room for the current frame's new tiles.
struct FallbackScale {
  float rasterScale = 1.0f;
  std::unordered_set<TileKey, TileKeyHash> tiles = {};
};

/**
 * Resolves the fallback tree levels for one frame and creates their display and raster tasks.
 */
class TileFallbackTree {
 public:
  // Builds the coverage snapshots for the viewport at the given zoom scale.
  TileFallbackTree(TileStorage* storage, float zoomScale, const Rect& renderRect, int levelCount);

  // Returns the number of fallback tree levels retained for this frame.
  int levelCount() const {
    return static_cast<int>(coverages.size());
  }

  // Appends the tasks and skipped rects used to display one viewport cell from fallback tiles.
  void appendFallbackTasks(const std::pair<int, int>& cell, std::vector<DrawTask>* screenTasks,
                           std::vector<Rect>* skippedRects);

  // Creates tasks for missing coarsest or refined tree tiles among the fallback cells.
  void rasterizeFallbackTiles(const Surface* surface,
                              const std::vector<std::pair<int, int>>& fallbackCells,
                              bool viewportChanged, int* remainingRefinements,
                              std::vector<DrawTask>* tileTasks);

  // Tops up retained coarser levels once exact tiles are complete; returns true when more frames
  // can make progress.
  bool topUpChain(const Surface* surface, bool exactTilesComplete,
                  std::vector<DrawTask>* tileTasks);

 private:
  struct RefineCandidate {
    size_t coverageIndex = 0;
    int tileX = 0;
    int tileY = 0;
  };

  enum class CellResolveMode { Check, Append };

  enum class TreeTileKind { Refined, BaseOptional, BaseRequired };

  static bool CompareRefineCandidate(const RefineCandidate& a, const RefineCandidate& b);

  void ensureFallbackScales();

  void rasterizeUncoveredCells(const Surface* surface,
                               const std::vector<std::pair<int, int>>& fallbackCells,
                               int* remainingRefinements, std::vector<DrawTask>* tileTasks);

  std::vector<RefineCandidate> collectRefineCandidates(
      const std::vector<std::pair<int, int>>& fallbackCells);

  void refineVisibleFallbacks(const Surface* surface, std::vector<RefineCandidate> candidates,
                              int* remainingRefinements, std::vector<DrawTask>* tileTasks);

  bool hasUncoveredSubTile(const std::pair<int, int>& cell);

  bool resolveCellFallback(int tileX, int tileY, std::vector<DrawTask>* tasks,
                           std::vector<Rect>* backgroundRects, CellResolveMode mode);

  size_t rasterizeTiles(const Surface* surface, const std::vector<std::pair<int, int>>& cells,
                        TreeLevelCoverage* coverage, std::vector<DrawTask>* tileTasks,
                        TreeTileKind kind = TreeTileKind::Refined);

  TileStorage* storage = nullptr;
  TilePool* tilePool = nullptr;
  float zoomScale = 1.0f;
  int tileSize = 0;
  Rect renderRect = {};
  std::vector<TreeLevelCoverage> coverages = {};
  std::vector<FallbackScale> fallbackScales = {};
  bool fallbackScalesReady = false;
};
}  // namespace tgfx
