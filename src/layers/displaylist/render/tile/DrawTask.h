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

#include <limits>
#include <memory>
#include <utility>
#include <vector>
#include "core/utils/Log.h"
#include "layers/TilePool.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class DrawTask {
 public:
  // Default tree level for tasks that do not rasterize a tree level, such as current-scale tasks. It sorts
  // after every real tree level.
  static constexpr int NO_TREE_LEVEL = std::numeric_limits<int>::min();

  // Creates a rasterization task for one tile. An empty drawRect covers the whole tile.
  DrawTask(std::shared_ptr<Tile> tile, int tileSize, float rasterScale, const Rect& drawRect = {})
      : tiles({std::move(tile)}) {
    calculateRects(tileSize, drawRect, 1.0f);
    _rasterScale = rasterScale;
    _coversTiles = computeCoversTiles(tileSize, drawRect);
  }

  // Creates a rasterization task for the continuous area described by drawRect, covered by tiles
  // from one atlas.
  DrawTask(std::vector<std::shared_ptr<Tile>> tiles, int tileSize, float rasterScale,
           const Rect& drawRect)
      : tiles(std::move(tiles)) {
    DEBUG_ASSERT(!drawRect.isEmpty());
    calculateRects(tileSize, drawRect, 1.0f);
    _rasterScale = rasterScale;
    _coversTiles = computeCoversTiles(tileSize, drawRect);
  }

  // Creates a display task that draws one cached tile into drawRect, scaled by displayScale.
  DrawTask(std::shared_ptr<Tile> tile, int tileSize, const Rect& drawRect,
           float displayScale = 1.0f)
      : tiles({std::move(tile)}), _identityScale(displayScale == 1.0f) {
    calculateRects(tileSize, drawRect, displayScale);
  }

  /**
   * Returns the index of the atlas in the surface caches.
   */
  size_t sourceIndex() const {
    return tiles.front()->sourceIndex;
  }

  /**
   * Returns the source rectangle of the tile in the atlas.
   */
  const Rect& sourceRect() const {
    return _sourceRect;
  }

  /**
   * Returns the rectangle of the tile in its rasterization cells. Screen tasks use the zoomed
   * display list cells.
   */
  const Rect& tileRect() const {
    return _tileRect;
  }

  const Rect& strictRect() const {
    return _strictRect;
  }

  const std::vector<std::shared_ptr<Tile>>& getTiles() const {
    return tiles;
  }

  bool identityScale() const {
    return _identityScale;
  }

  /**
   * Returns the scale from layer space to the raster cells of the tiles this task rasterizes. Only
   * rasterization tasks set it.
   */
  float rasterScale() const {
    return _rasterScale;
  }

  /**
   * Returns true if the task rasterizes the whole area of its tiles, which is required to judge
   * them blank.
   */
  bool coversTiles() const {
    return _coversTiles;
  }

  /**
   * Returns true if the frame budget may drop the task. Required tasks that are always drawn
   * include dirty repairs, Smooth base tiles, pending exact redraws, and current-scale tiles drawn by a zoom-in
   * without fallback.
   */
  bool optional() const {
    return _optional;
  }

  void setOptional(bool optional) {
    _optional = optional;
  }

  /**
   * Returns true if the task rasterizes the coarsest tree level for cells nothing else covers. It
   * is drawn when its estimated cost fits the frame budget, or when starvation forcing admits it.
   */
  bool isBase() const {
    return _base;
  }

  void setBase(bool base) {
    _base = base;
  }

  /**
   * Returns the tree level the task rasterizes, or NO_TREE_LEVEL for a current-scale task.
   */
  int treeLevel() const {
    return _treeLevel;
  }

  void setTreeLevel(int level) {
    _treeLevel = level;
  }

 private:
  // Hold strong references to tiles to ensure the pool doesn't evict them.
  std::vector<std::shared_ptr<Tile>> tiles = {};
  Rect _sourceRect = {};
  Rect _tileRect = {};
  Rect _strictRect = {};
  bool _identityScale = true;
  bool _coversTiles = false;
  float _rasterScale = 0.0f;
  bool _optional = false;
  bool _base = false;
  int _treeLevel = NO_TREE_LEVEL;

  bool computeCoversTiles(int tileSize, const Rect& drawRect) const {
    if (drawRect.isEmpty()) {
      return true;
    }
    for (auto& tile : tiles) {
      if (!drawRect.contains(tile->getTileRect(tileSize))) {
        return false;
      }
    }
    return true;
  }

  void calculateRects(int tileSize, const Rect& drawRect, float scale) {
    DEBUG_ASSERT(!tiles.empty());
#if DEBUG
    for (const auto& tile : tiles) {
      DEBUG_ASSERT(tile->sourceIndex == tiles.front()->sourceIndex);
    }
#endif
    auto& tile = tiles.front();
    _tileRect = drawRect.isEmpty() ? tile->getTileRect(tileSize) : drawRect;
    _sourceRect = _tileRect;
    auto offsetX = (tile->sourceX - tile->tileX) * tileSize;
    auto offsetY = (tile->sourceY - tile->tileY) * tileSize;
    _sourceRect.offset(static_cast<float>(offsetX), static_cast<float>(offsetY));
    _tileRect.scale(scale, scale);
    _strictRect = tile->getSourceRect(tileSize);
  }
};
}  // namespace tgfx
