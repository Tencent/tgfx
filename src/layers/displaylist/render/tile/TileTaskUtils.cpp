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
#include "layers/displaylist/render/tile/TileTaskUtils.h"
#include <algorithm>
#include <vector>
#include "core/utils/TileSortCompareFunc.h"
#include "layers/TilePool.h"
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/render/DisplayListRenderer.h"
#include "layers/displaylist/render/tile/DrawTask.h"
#include "tgfx/core/Matrix.h"

namespace tgfx {
Point GetViewportOrigin(const DisplayListRenderParams& params) {
  return {-params.contentOffset.x, -params.contentOffset.y};
}

bool TaskReferencesTile(const DrawTask& task, const std::shared_ptr<Tile>& tile) {
  const auto& tiles = task.getTiles();
  return std::find(tiles.begin(), tiles.end(), tile) != tiles.end();
}

static bool TaskFullyCoversTile(const DrawTask& task, const std::shared_ptr<Tile>& tile) {
  return task.coversTiles() && TaskReferencesTile(task, tile);
}

bool HasQueuedTileTask(const std::vector<DrawTask>& tasks, const std::shared_ptr<Tile>& tile,
                       float rasterScale, bool requireSingleTile) {
  for (const auto& task : tasks) {
    if (!TaskFullyCoversTile(task, tile)) {
      continue;
    }
    if (requireSingleTile && (task.rasterScale() != rasterScale || task.getTiles().size() != 1)) {
      continue;
    }
    return true;
  }
  return false;
}

std::vector<Rect> GetNonIntersectingRects(const Rect& a, const Rect& b) {
  std::vector<Rect> rects = {};
  auto leftRect = Rect::MakeLTRB(a.left, a.top, b.left, b.bottom);
  if (!leftRect.isEmpty()) {
    rects.emplace_back(leftRect);
  }
  auto topRect = Rect::MakeLTRB(b.left, a.top, a.right, b.top);
  if (!topRect.isEmpty()) {
    rects.emplace_back(topRect);
  }
  auto rightRect = Rect::MakeLTRB(b.right, b.top, a.right, a.bottom);
  if (!rightRect.isEmpty()) {
    rects.emplace_back(rightRect);
  }
  auto bottomRect = Rect::MakeLTRB(a.left, b.bottom, b.right, a.bottom);
  if (!bottomRect.isEmpty()) {
    rects.emplace_back(bottomRect);
  }
  return rects;
}

std::vector<std::pair<int, int>> GenerateTiles(int startX, int endX, int startY, int endY) {
  std::vector<std::pair<int, int>> tiles;
  for (auto tileY = startY; tileY < endY; ++tileY) {
    for (auto tileX = startX; tileX < endX; ++tileX) {
      tiles.emplace_back(tileX, tileY);
    }
  }
  return tiles;
}

struct TileDistanceComparator {
  Point center = {};
  float tileSize = 1.0f;
  bool operator()(const std::pair<int, int>& a, const std::pair<int, int>& b) const {
    return TileSortCompareFunc(center, tileSize, a, b);
  }
};

std::vector<std::pair<int, int>> GetSortedTiles(int startX, int endX, int startY, int endY,
                                                int tileSize, const Point& mousePosition) {
  auto tiles = GenerateTiles(startX, endX, startY, endY);
  std::sort(tiles.begin(), tiles.end(),
            TileDistanceComparator{mousePosition, static_cast<float>(tileSize)});
  return tiles;
}

bool CompareDrawTaskSourceIndex(const DrawTask& a, const DrawTask& b) {
  return a.sourceIndex() < b.sourceIndex();
}

struct OptionalTaskOrderComparator {
  const std::vector<DrawTask>* tileTasks = nullptr;
  bool operator()(size_t a, size_t b) const {
    return (*tileTasks)[a].treeLevel() > (*tileTasks)[b].treeLevel();
  }
};

void SortOptionalTasksByTreeLevel(std::vector<size_t>* order,
                                  const std::vector<DrawTask>& tileTasks) {
  std::stable_sort(order->begin(), order->end(), OptionalTaskOrderComparator{&tileTasks});
}

bool IntersectsAnyRect(const Rect& rect, const std::vector<Rect>& rects) {
  for (auto& other : rects) {
    if (Rect::Intersects(rect, other)) {
      return true;
    }
  }
  return false;
}

std::vector<std::shared_ptr<Tile>> GetTilesUnderRect(const TilePool* tilePool, float rasterScale,
                                                     int tileSize, const Rect& rect,
                                                     bool* continuous) {
  *continuous = false;
  if (rect.isEmpty()) {
    return {};
  }
  auto range = GetTileRange(rect, tileSize);
  auto startX = range.startX;
  auto startY = range.startY;
  auto endX = range.startX + range.countX;
  auto endY = range.startY + range.countY;
  auto requestCount = static_cast<size_t>(endX - startX) * static_cast<size_t>(endY - startY);
  std::vector<std::shared_ptr<Tile>> tiles = {};
  if (requestCount < tilePool->size()) {
    tiles.reserve(requestCount);
    for (auto tileY = startY; tileY < endY; ++tileY) {
      for (auto tileX = startX; tileX < endX; ++tileX) {
        auto tile = tilePool->find({tileX, tileY, rasterScale});
        if (tile != nullptr && tile->ready) {
          tiles.push_back(std::move(tile));
        }
      }
    }
  } else {
    for (auto& key : tilePool->keys()) {
      if (key.rasterScale == rasterScale && key.tileX >= startX && key.tileX < endX &&
          key.tileY >= startY && key.tileY < endY) {
        auto tile = tilePool->find(key);
        if (tile != nullptr && tile->ready) {
          tiles.push_back(std::move(tile));
        }
      }
    }
  }
  if (tiles.size() == requestCount && !tiles.empty()) {
    auto& first = tiles.front();
    *continuous = true;
    for (auto& tile : tiles) {
      if (tile->sourceIndex != first->sourceIndex ||
          tile->tileX - first->tileX != tile->sourceX - first->sourceX ||
          tile->tileY - first->tileY != tile->sourceY - first->sourceY) {
        *continuous = false;
        break;
      }
    }
  }
  return tiles;
}

static ScreenCellState ClassifyCell(TilePool* tilePool, const BlankTileSet* blankTiles,
                                    float zoomScale, int tileX, int tileY,
                                    std::shared_ptr<Tile>* tileOut) {
  TileKey key = {tileX, tileY, zoomScale};
  auto tile = tilePool->find(key);
  if (tile != nullptr && !tile->ready) {
    return ScreenCellState::Pending;
  }
  if (tile != nullptr) {
    tilePool->touch(key);
    if (tileOut != nullptr) {
      *tileOut = tile;
    }
    return ScreenCellState::Drawn;
  }
  if (blankTiles->contains(key)) {
    return ScreenCellState::Blank;
  }
  return ScreenCellState::Missing;
}

DrawTask MakeScreenTask(const std::shared_ptr<Tile>& tile, int tileSize, const Rect& renderRect,
                        const Point& viewportOrigin) {
  const auto tileRect = tile->getTileRect(tileSize, &renderRect);
  const auto sourceLeft = static_cast<float>(tile->sourceX * tileSize) +
                          (tileRect.left - static_cast<float>(tile->tileX * tileSize));
  const auto sourceTop = static_cast<float>(tile->sourceY * tileSize) +
                         (tileRect.top - static_cast<float>(tile->tileY * tileSize));
  const auto sourceRect =
      Rect::MakeXYWH(sourceLeft, sourceTop, tileRect.width(), tileRect.height());
  return DrawTask(tile, tileSize, sourceRect, MapZoomRectToViewport(tileRect, viewportOrigin),
                  true);
}

ScreenCellState DispatchScreenCell(TilePool* tilePool, const BlankTileSet* blankTiles,
                                   float zoomScale, int tileSize, const Rect& renderRect,
                                   const Point& viewportOrigin, const std::pair<int, int>& cell,
                                   std::vector<DrawTask>* screenTasks,
                                   std::vector<Rect>* skippedRects) {
  std::shared_ptr<Tile> tile = nullptr;
  auto state = ClassifyCell(tilePool, blankTiles, zoomScale, cell.first, cell.second, &tile);
  if (state == ScreenCellState::Drawn) {
    screenTasks->push_back(MakeScreenTask(tile, tileSize, renderRect, viewportOrigin));
  } else if (state == ScreenCellState::Blank) {
    const auto blankRect = GetClippedTileRect(cell.first, cell.second, tileSize, renderRect);
    skippedRects->push_back(MapZoomRectToViewport(blankRect, viewportOrigin));
  }
  return state;
}

// Fills the matrix and clip rect a task's tile is drawn with, and returns its raster scale.
float GetTileDrawGeometry(const DrawTask& task, Matrix* viewMatrix, Rect* clipRect) {
  auto rasterScale = task.rasterScale();
  DEBUG_ASSERT(rasterScale != 0.0f);
  *viewMatrix = Matrix::MakeScale(rasterScale);
  auto& tileRect = task.tileRect();
  auto& sourceRect = task.sourceRect();
  auto offsetX = sourceRect.left - tileRect.left;
  auto offsetY = sourceRect.top - tileRect.top;
  viewMatrix->postTranslate(offsetX, offsetY);
  *clipRect = tileRect;
  clipRect->offset(offsetX, offsetY);
  return rasterScale;
}

bool CoversRect(const TilePool& tilePool, const BlankTileSet& blankTiles, float rasterScale,
                int tileSize, const Rect& rect) {
  if (rect.isEmpty()) {
    return true;
  }
  auto range = GetTileRange(rect, tileSize);
  for (auto tileY = range.startY; tileY < range.startY + range.countY; ++tileY) {
    for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
      TileKey key = {tileX, tileY, rasterScale};
      auto tile = tilePool.find(key);
      if ((tile == nullptr || !tile->ready) && !blankTiles.contains(key)) {
        return false;
      }
    }
  }
  return true;
}

bool IsFallbackScale(float rasterScale, int baseLevel, int levelCount) {
  int level = 0;
  if (!IsTileLevelScale(rasterScale, &level)) {
    return false;
  }
  return level >= baseLevel && level < baseLevel + levelCount;
}

}  // namespace tgfx
