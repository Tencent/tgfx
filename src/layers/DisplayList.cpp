/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "tgfx/layers/DisplayList.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include "core/utils/DecomposeRects.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "core/utils/TileSortCompareFunc.h"
#include "gpu/DrawingManager.h"
#include "layers/BackgroundHandler.h"
#include "layers/BackgroundSnapshotMap.h"
#include "layers/BackgroundSource.h"
#include "layers/CaptureCulling.h"
#include "layers/CrossPassCache.h"
#include "layers/DrawArgs.h"
#include "layers/RootLayer.h"
#include "layers/TilePool.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
static constexpr size_t MAX_DIRTY_REGION_FRAMES = 5;

static constexpr float DIRTY_REGION_ANTIALIAS_MARGIN = 0.5f;
static constexpr int MIN_TILE_SIZE = 16;
static constexpr int MAX_TILE_SIZE = 2048;
static constexpr int MAX_ATLAS_SIZE = 4096;
static constexpr size_t BLANK_MARKS_PER_TILE = 4;
// The size of the cells a tile is split into when it is filled from the tiles of another scale.
static constexpr int FALLBACK_GRID_SIZE = 64;
// How many of the scales the pool holds are tried when a cell is filled from another scale. The
// closest ones are the sharpest, and every further scale multiplies the pool lookups.
static constexpr size_t MAX_FALLBACK_SCALES = 4;
// Number of rects the per-layer cull loop can afford.
static constexpr size_t MAX_CULL_RECTS = 32;
// Frames in a row that may skip every optional tile before one is drawn anyway.
static constexpr int BUDGET_STARVE_FRAMES = 4;
// Estimated capture time in microseconds per background footprint, a conservative heuristic for
// the tree replay a capture costs, used to decide whether an optional tile fits the frame budget.
static constexpr double CAPTURE_US_PER_FOOTPRINT = 300.0;

static double ElapsedMicroseconds(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
      .count();
}

static Rect MapZoomRectToWorld(const Rect& zoomRect, const Matrix& inverseViewMatrix) {
  auto worldRect = inverseViewMatrix.mapRect(zoomRect);
  worldRect.roundOut();
  return worldRect;
}

static bool MapRenderRectsToWorld(const std::vector<Rect>& renderRects, const Matrix& viewMatrix,
                                  std::vector<Rect>* worldRects, Rect* surfaceUnion = nullptr) {
  Matrix inverse = Matrix::I();
  if (!viewMatrix.invert(&inverse)) {
    return false;
  }
  worldRects->reserve(renderRects.size());
  for (const auto& rect : renderRects) {
    if (rect.isEmpty()) {
      continue;
    }
    if (surfaceUnion != nullptr) {
      surfaceUnion->join(rect);
    }
    worldRects->push_back(MapZoomRectToWorld(rect, inverse));
  }
  return true;
}

static bool BudgetExceeded(bool budgetEnabled, std::chrono::steady_clock::time_point start,
                           double budgetUs) {
  return budgetEnabled && ElapsedMicroseconds(start) > budgetUs;
}

static bool BaseTaskFits(int level, size_t footprintCount, bool budgetEnabled,
                         std::chrono::steady_clock::time_point start, double budgetUs,
                         const std::unordered_map<int, double>& baseCosts) {
  if (!budgetEnabled) {
    return true;
  }
  auto measured = baseCosts.find(level);
  auto measuredUs = measured != baseCosts.end() ? measured->second : 0.0;
  auto estimateUs =
      std::max(static_cast<double>(footprintCount) * CAPTURE_US_PER_FOOTPRINT, measuredUs);
  return ElapsedMicroseconds(start) + estimateUs <= budgetUs;
}

static bool captureCullingEnabledForTests = true;

bool CaptureCullingEnabledForTests() {
  return captureCullingEnabledForTests;
}

void SetCaptureCullingEnabledForTests(bool enabled) {
  captureCullingEnabledForTests = enabled;
}

class DrawTask {
 public:
  DrawTask(std::shared_ptr<Tile> tile, int tileSize, float rasterScale, const Rect& drawRect = {})
      : tiles({std::move(tile)}) {
    calculateRects(tileSize, drawRect, 1.0f);
    _rasterScale = rasterScale;
    _coversTiles = ComputeCoversTiles(tileSize, drawRect);
  }

  DrawTask(std::vector<std::shared_ptr<Tile>> tiles, int tileSize, float rasterScale,
           const Rect& drawRect)
      : tiles(std::move(tiles)) {
    DEBUG_ASSERT(!drawRect.isEmpty());
    calculateRects(tileSize, drawRect, 1.0f);
    _rasterScale = rasterScale;
    _coversTiles = ComputeCoversTiles(tileSize, drawRect);
  }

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
   * Returns the rectangle of the tile in the grid of rasterScale(). Screen tasks use the zoomed
   * display list grid.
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
   * Returns the scale from layer space to the raster grid of the tiles this task rasterizes. Only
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
   * include dirty repairs, Smooth base tiles, pending exact redraws, and grids drawn by a zoom-in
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
   * Returns the tree level the task rasterizes, or -1 for a grid task.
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
  int _treeLevel = -1;

  bool ComputeCoversTiles(int tileSize, const Rect& drawRect) const {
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

static bool TaskReferencesTile(const DrawTask& task, const std::shared_ptr<Tile>& tile) {
  const auto& tiles = task.getTiles();
  return std::find(tiles.begin(), tiles.end(), tile) != tiles.end();
}

static bool TaskFullyCoversTile(const DrawTask& task, const std::shared_ptr<Tile>& tile) {
  return task.coversTiles() && TaskReferencesTile(task, tile);
}

static bool HasQueuedTileTask(const std::vector<DrawTask>& tasks, const std::shared_ptr<Tile>& tile,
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

static std::vector<Rect> GetNonIntersectingRects(const Rect& a, const Rect& b) {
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

static float ToZoomScaleFloat(int64_t zoomScaleInt, int64_t precision) {
  if (zoomScaleInt < 0) {
    return static_cast<float>(precision) / static_cast<float>(-zoomScaleInt);
  }
  return static_cast<float>(zoomScaleInt) / static_cast<float>(precision);
}

static int64_t ToZoomScaleInt(float zoomScaleFloat, int64_t precision) {
  if (zoomScaleFloat < 0.0f || FloatNearlyZero(zoomScaleFloat)) {
    return 0;
  }
  if (zoomScaleFloat < 1.0f) {
    return -static_cast<int64_t>(std::roundf(static_cast<float>(precision) / zoomScaleFloat));
  }
  return static_cast<int64_t>(std::roundf(static_cast<float>(precision) * zoomScaleFloat));
}

static int64_t ChangeZoomScalePrecision(int64_t zoomScaleInt, int oldPrecision, int newPrecision) {
  return static_cast<int64_t>(
      std::roundf(static_cast<float>(zoomScaleInt) * static_cast<float>(newPrecision) /
                  static_cast<float>(oldPrecision)));
}

static std::vector<std::pair<int, int>> GenerateGridTiles(int startX, int endX, int startY,
                                                          int endY) {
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

struct OptionalTaskOrderComparator {
  const std::vector<DrawTask>* tileTasks = nullptr;
  bool operator()(size_t a, size_t b) const {
    return (*tileTasks)[a].treeLevel() > (*tileTasks)[b].treeLevel();
  }
};

static bool CompareDrawTaskSourceIndex(const DrawTask& a, const DrawTask& b) {
  return a.sourceIndex() < b.sourceIndex();
}

static std::vector<std::pair<int, int>> GetSortedTiles(int startX, int endX, int startY, int endY,
                                                       int tileSize, const Point& mousePosition) {
  auto tiles = GenerateGridTiles(startX, endX, startY, endY);
  std::sort(tiles.begin(), tiles.end(),
            TileDistanceComparator{mousePosition, static_cast<float>(tileSize)});
  return tiles;
}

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

  // Returns the rectangle in this level's rasterization grid.
  Rect toRaster(const Rect& zoomRect) const {
    auto rect = zoomRect;
    rect.scale(zoomToRaster, zoomToRaster);
    return rect;
  }
};

// The cells of a rasterization grid that a rect covers.
struct TileRange {
  int startX = 0;
  int startY = 0;
  int countX = 0;
  int countY = 0;
};

struct SubCellGrid {
  float originX = 0.0f;
  float originY = 0.0f;
  int count = 1;
  float size = 0.0f;
  Rect cellRect = {};
  Rect renderRect = {};

  SubCellGrid(int tileX, int tileY, int tileSize, const Rect& clipRect) {
    originX = static_cast<float>(tileX) * static_cast<float>(tileSize);
    originY = static_cast<float>(tileY) * static_cast<float>(tileSize);
    count = std::max(tileSize / FALLBACK_GRID_SIZE, 1);
    size = static_cast<float>(tileSize) / static_cast<float>(count);
    cellRect = Rect::MakeXYWH(originX, originY, static_cast<float>(tileSize),
                              static_cast<float>(tileSize));
    cellRect.intersect(clipRect);
    renderRect = clipRect;
  }

  Rect subCellRect(int gridX, int gridY) const {
    return Rect::MakeXYWH(originX + static_cast<float>(gridX) * size,
                          originY + static_cast<float>(gridY) * size, size, size);
  }
};

enum class ScreenCellState { Drawn, Pending, Blank, Missing };

static ScreenCellState ClassifyScreenCell(TilePool* tilePool, const BlankTileSet* blankTiles,
                                          float zoomScale, int tileX, int tileY,
                                          std::shared_ptr<Tile>* tileOut) {
  TileKey key = {tileX, tileY, zoomScale};
  auto tile = tilePool->find(key);
  if (tile != nullptr && !tile->drawn) {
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

static TileRange GetTileRange(const Rect& rect, int tileSize) {
  auto tileSizeFloat = static_cast<float>(tileSize);
  TileRange range = {};
  range.startX = FloatFloorToInt(rect.left / tileSizeFloat);
  range.startY = FloatFloorToInt(rect.top / tileSizeFloat);
  range.countX = FloatCeilToInt(rect.right / tileSizeFloat) - range.startX;
  range.countY = FloatCeilToInt(rect.bottom / tileSizeFloat) - range.startY;
  return range;
}

// Looks up every tile of the retained fallback levels inside the viewport, levelCount levels in all
// starting from L. Hits are touched regardless of whether the frame displays them, which is what
// keeps the coarse levels from being evicted.
static std::vector<TreeLevelCoverage> CollectTreeCoverages(TilePool* tilePool,
                                                           const BlankTileSet* blankTiles,
                                                           float zoomScale, const Rect& renderRect,
                                                           int tileSize, int levelCount) {
  std::vector<TreeLevelCoverage> coverages = {};
  coverages.reserve(static_cast<size_t>(levelCount));
  auto baseLevel = GetTileLevel(zoomScale);
  for (int i = 0; i < levelCount; ++i) {
    TreeLevelCoverage coverage = {};
    coverage.level = baseLevel + i;
    coverage.rasterScale = GetTileRasterScale(coverage.level);
    coverage.zoomToRaster = coverage.rasterScale / zoomScale;
    auto rasterRect = coverage.toRaster(renderRect);
    auto range = GetTileRange(rasterRect, tileSize);
    coverage.startX = range.startX;
    coverage.startY = range.startY;
    coverage.countX = range.countX;
    coverage.countY = range.countY;
    auto cellCount = static_cast<size_t>(coverage.countX * coverage.countY);
    coverage.tiles.resize(cellCount);
    coverage.blanks.resize(cellCount, false);
    for (auto tileY = coverage.startY; tileY < coverage.startY + coverage.countY; ++tileY) {
      for (auto tileX = coverage.startX; tileX < coverage.startX + coverage.countX; ++tileX) {
        TileKey key = {tileX, tileY, coverage.rasterScale};
        auto tile = tilePool->find(key);
        if (tile != nullptr && !tile->drawn) {
          tile = nullptr;
        }
        if (tile != nullptr) {
          tilePool->touch(key);
          coverage.tileAt(tileX, tileY) = std::move(tile);
        } else if (blankTiles->contains(key)) {
          coverage.blanks[coverage.indexOf(tileX, tileY)] = true;
        }
      }
    }
    coverages.push_back(std::move(coverage));
  }
  return coverages;
}

// One fallback scale together with the keys of the drawn tiles of the pool at that scale that
// reach the viewport. The tiles are stored as keys because holding the tiles themselves would keep
// the pool from evicting them to make room for the current frame's new tiles.
struct FallbackScale {
  float rasterScale = 1.0f;
  std::unordered_set<TileKey, TileKeyHash> tiles = {};
};

struct FallbackScaleComparator {
  float zoomScale = 1.0f;
  bool operator()(const FallbackScale& a, const FallbackScale& b) const {
    auto distanceA = std::abs(std::log2(a.rasterScale / zoomScale));
    auto distanceB = std::abs(std::log2(b.rasterScale / zoomScale));
    if (distanceA != distanceB) {
      return distanceA < distanceB;
    }
    return a.rasterScale > b.rasterScale;
  }
};

// The scales the pool holds drawn tiles at besides the current one and the tree levels the
// coverages already report, ordered from the one closest to it. Tree levels are handled by
// FindFinestCoverage, so they stay out of the limited scale slots; the remaining scales fill a
// sub-cell only when one of them covers the whole sub-cell. At the same distance a scale finer than
// the current one comes first, so the sharper tile shows.
static std::vector<FallbackScale> CollectFallbackScales(
    const TilePool* tilePool, float zoomScale, const Rect& renderRect, int tileSize,
    const std::vector<TreeLevelCoverage>& coverages) {
  std::vector<FallbackScale> scales = {};
  for (const auto& key : tilePool->keys()) {
    if (key.rasterScale == zoomScale) {
      continue;
    }
    auto coveredByTreeLevel = false;
    for (const auto& coverage : coverages) {
      if (coverage.rasterScale == key.rasterScale) {
        coveredByTreeLevel = true;
        break;
      }
    }
    if (coveredByTreeLevel) {
      continue;
    }
    auto tile = tilePool->find(key);
    if (tile == nullptr || !tile->drawn) {
      continue;
    }
    auto scaledRect = renderRect;
    auto ratio = key.rasterScale / zoomScale;
    scaledRect.scale(ratio, ratio);
    if (!Rect::Intersects(tile->getTileRect(tileSize), scaledRect)) {
      continue;
    }
    FallbackScale* target = nullptr;
    for (auto& scale : scales) {
      if (scale.rasterScale == key.rasterScale) {
        target = &scale;
        break;
      }
    }
    if (target == nullptr) {
      scales.push_back({key.rasterScale, {}});
      target = &scales.back();
    }
    target->tiles.insert(key);
  }
  std::stable_sort(scales.begin(), scales.end(), FallbackScaleComparator{zoomScale});
  if (scales.size() > MAX_FALLBACK_SCALES) {
    scales.resize(MAX_FALLBACK_SCALES);
  }
  return scales;
}

// Returns true when the drawn tiles of a fallback scale fully cover zoomRect and stores the
// covering tile range. The tile keys of the scale decide coverage, so a scale whose tiles only
// cover part of the rect is rejected instead of combining it with another scale.
static bool ScaleFullyCoversRect(const FallbackScale& scale, float zoomScale, const Rect& zoomRect,
                                 int tileSize, TileRange* rangeOut) {
  auto scaleRatio = scale.rasterScale / zoomScale;
  if (!(scaleRatio > 0.0f) || !std::isfinite(scaleRatio)) {
    return false;
  }
  auto rasterRect = zoomRect;
  rasterRect.scale(scaleRatio, scaleRatio);
  if (!std::isfinite(rasterRect.left) || !std::isfinite(rasterRect.top) ||
      !std::isfinite(rasterRect.right) || !std::isfinite(rasterRect.bottom)) {
    return false;
  }
  const auto tileSizeDouble = static_cast<double>(tileSize);
  const auto startXd = std::floor(static_cast<double>(rasterRect.left) / tileSizeDouble);
  const auto startYd = std::floor(static_cast<double>(rasterRect.top) / tileSizeDouble);
  const auto endXd = std::ceil(static_cast<double>(rasterRect.right) / tileSizeDouble);
  const auto endYd = std::ceil(static_cast<double>(rasterRect.bottom) / tileSizeDouble);
  const auto countXd = endXd - startXd;
  const auto countYd = endYd - startYd;
  if (!(countXd > 0.0) || !(countYd > 0.0)) {
    return false;
  }
  const auto tileCount = static_cast<double>(scale.tiles.size());
  if (countXd > tileCount || countYd > tileCount || countXd * countYd > tileCount) {
    return false;
  }
  const auto minCoord = static_cast<double>(std::numeric_limits<int32_t>::min());
  const auto maxCoord = static_cast<double>(std::numeric_limits<int32_t>::max());
  if (startXd < minCoord || startYd < minCoord || endXd > maxCoord || endYd > maxCoord) {
    return false;
  }
  const auto startX = static_cast<int32_t>(startXd);
  const auto startY = static_cast<int32_t>(startYd);
  const auto countX = static_cast<int32_t>(countXd);
  const auto countY = static_cast<int32_t>(countYd);
  for (auto tileY = startY; tileY < startY + countY; ++tileY) {
    for (auto tileX = startX; tileX < startX + countX; ++tileX) {
      if (scale.tiles.find({tileX, tileY, scale.rasterScale}) == scale.tiles.end()) {
        return false;
      }
    }
  }
  if (rangeOut != nullptr) {
    rangeOut->startX = startX;
    rangeOut->startY = startY;
    rangeOut->countX = countX;
    rangeOut->countY = countY;
  }
  return true;
}

// Draws one sub-cell of the zoom grid from the first fallback scale whose drawn tiles fully cover
// it. The sub-cell is owned by a single scale; when no scale covers it completely it is left to
// the background.
static bool AppendSubCellScaleTasks(const std::vector<FallbackScale>& scales, TilePool* tilePool,
                                    float zoomScale, const Rect& subCellRect, int tileSize,
                                    std::vector<DrawTask>* tasks) {
  for (const auto& scale : scales) {
    TileRange range = {};
    if (!ScaleFullyCoversRect(scale, zoomScale, subCellRect, tileSize, &range)) {
      continue;
    }
    auto available = true;
    for (auto tileY = range.startY; tileY < range.startY + range.countY && available; ++tileY) {
      for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
        auto tile = tilePool->find({tileX, tileY, scale.rasterScale});
        if (tile == nullptr || !tile->drawn) {
          available = false;
          break;
        }
      }
    }
    if (!available) {
      continue;
    }
    auto scaleRatio = scale.rasterScale / zoomScale;
    auto invScale = 1.0f / scaleRatio;
    auto rasterRect = subCellRect;
    rasterRect.scale(scaleRatio, scaleRatio);
    for (auto tileY = range.startY; tileY < range.startY + range.countY; ++tileY) {
      for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
        TileKey key = {tileX, tileY, scale.rasterScale};
        auto tile = tilePool->find(key);
        auto drawRect = Rect::MakeXYWH(static_cast<float>(tileX) * static_cast<float>(tileSize),
                                       static_cast<float>(tileY) * static_cast<float>(tileSize),
                                       static_cast<float>(tileSize), static_cast<float>(tileSize));
        if (!drawRect.intersect(rasterRect)) {
          continue;
        }
        tasks->emplace_back(tile, tileSize, drawRect, invScale);
        tilePool->touch(key);
      }
    }
    return true;
  }
  return false;
}

static TreeLevelCoverage* FindFinestCoverage(std::vector<TreeLevelCoverage>* coverages,
                                             const Rect& zoomRect, int tileSize) {
  for (auto& coverage : *coverages) {
    auto range = GetTileRange(coverage.toRaster(zoomRect), tileSize);
    bool covered = true;
    for (auto tileY = range.startY; tileY < range.startY + range.countY && covered; ++tileY) {
      for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
        if (!coverage.isCovered(tileX, tileY)) {
          covered = false;
          break;
        }
      }
    }
    if (covered) {
      return &coverage;
    }
  }
  return nullptr;
}

// Returns the tiles of a level that are neither cached nor blank under any of the given zoomed
// rects, each listed once, in the raster grid of that level.
static std::vector<std::pair<int, int>> CollectMissingTreeTiles(const TreeLevelCoverage& coverage,
                                                                const std::vector<Rect>& zoomRects,
                                                                int tileSize) {
  std::vector<std::pair<int, int>> cells = {};
  std::unordered_set<size_t> requested = {};
  for (auto& rect : zoomRects) {
    auto range = GetTileRange(coverage.toRaster(rect), tileSize);
    for (auto tileY = range.startY; tileY < range.startY + range.countY; ++tileY) {
      for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
        if (!coverage.isCovered(tileX, tileY) &&
            requested.insert(coverage.indexOf(tileX, tileY)).second) {
          cells.emplace_back(tileX, tileY);
        }
      }
    }
  }
  return cells;
}

// Blank cells go to backgroundRects, in the zoomed display list grid.
static void AppendFallbackScreenTasks(TreeLevelCoverage* coverage, const Rect& zoomRect,
                                      int tileSize, std::vector<DrawTask>* tasks,
                                      std::vector<Rect>* backgroundRects) {
  auto rasterRect = coverage->toRaster(zoomRect);
  auto displayScale = 1.0f / coverage->zoomToRaster;
  auto range = GetTileRange(rasterRect, tileSize);
  for (auto tileY = range.startY; tileY < range.startY + range.countY; ++tileY) {
    for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
      auto drawRect = Rect::MakeXYWH(tileX * tileSize, tileY * tileSize, tileSize, tileSize);
      if (!drawRect.intersect(rasterRect)) {
        continue;
      }
      if (coverage->isBlank(tileX, tileY)) {
        drawRect.scale(displayScale, displayScale);
        backgroundRects->push_back(drawRect);
      } else {
        tasks->emplace_back(coverage->tileAt(tileX, tileY), tileSize, drawRect, displayScale);
      }
    }
  }
}

// Returns true when the drawn tiles of one fallback scale fully cover the whole sub-cell.
static bool HasSubCellScaleCoverage(const std::vector<FallbackScale>& scales, float zoomScale,
                                    const Rect& subCellRect, int tileSize) {
  for (const auto& scale : scales) {
    if (ScaleFullyCoversRect(scale, zoomScale, subCellRect, tileSize, nullptr)) {
      return true;
    }
  }
  return false;
}

// Resolves one cell of the zoom grid from the collected coverages and fallback scales. With checkOnly
// set it only reports whether any visible part of the cell has nothing to draw, returning early on
// the first uncovered sub-cell. Otherwise it appends the tasks and background rects for the cell.
static bool ResolveCellFallback(std::vector<TreeLevelCoverage>* coverages,
                                const std::vector<FallbackScale>& scales, TilePool* tilePool,
                                float zoomScale, int tileX, int tileY, int tileSize,
                                const Rect& renderRect, std::vector<DrawTask>* tasks,
                                std::vector<Rect>* backgroundRects, bool checkOnly) {
  SubCellGrid subCells(tileX, tileY, tileSize, renderRect);
  if (subCells.cellRect.isEmpty()) {
    return false;
  }
  const auto& cellRect = subCells.cellRect;
  if (coverages->empty()) {
    if (scales.empty()) {
      if (!checkOnly) {
        backgroundRects->push_back(cellRect);
      }
      return true;
    }
    if (!checkOnly &&
        AppendSubCellScaleTasks(scales, tilePool, zoomScale, cellRect, tileSize, tasks)) {
      return false;
    }
  } else {
    auto coverage = FindFinestCoverage(coverages, cellRect, tileSize);
    if (checkOnly) {
      if (coverage != nullptr) {
        return false;
      }
    } else if (coverage == &coverages->front()) {
      AppendFallbackScreenTasks(coverage, cellRect, tileSize, tasks, backgroundRects);
      return false;
    }
  }
  for (int gridY = 0; gridY < subCells.count; gridY++) {
    for (int gridX = 0; gridX < subCells.count; gridX++) {
      auto subCellRect = subCells.subCellRect(gridX, gridY);
      if (!subCellRect.intersect(subCells.renderRect)) {
        continue;
      }
      if (auto coverage = FindFinestCoverage(coverages, subCellRect, tileSize)) {
        if (!checkOnly) {
          AppendFallbackScreenTasks(coverage, subCellRect, tileSize, tasks, backgroundRects);
        }
      } else if (checkOnly) {
        if (!HasSubCellScaleCoverage(scales, zoomScale, subCellRect, tileSize)) {
          return true;
        }
      } else if (!AppendSubCellScaleTasks(scales, tilePool, zoomScale, subCellRect, tileSize,
                                          tasks)) {
        backgroundRects->push_back(subCellRect);
      }
    }
  }
  return false;
}

// Fills one cell of the zoom grid: the finest level covering the cell directly when it covers the
// whole cell, otherwise one sub-cell at a time so a cell the tree levels cover only in part still
// shows what they hold, the tiles of a full-covering fallback scale, then the background.
static void AppendCellFallbackTasks(std::vector<TreeLevelCoverage>* coverages,
                                    const std::vector<FallbackScale>& scales, TilePool* tilePool,
                                    float zoomScale, int tileX, int tileY, int tileSize,
                                    const Rect& renderRect, std::vector<DrawTask>* tasks,
                                    std::vector<Rect>* backgroundRects) {
  ResolveCellFallback(coverages, scales, tilePool, zoomScale, tileX, tileY, tileSize, renderRect,
                      tasks, backgroundRects, false);
}

// Returns true when any sub-cell of a zoom-grid cell is covered by neither a tree level nor another
// scale, and returns as soon as one is found.
static bool HasUncoveredSubCell(std::vector<TreeLevelCoverage>* coverages,
                                const std::vector<FallbackScale>& scales, float zoomScale,
                                const std::pair<int, int>& grid, int tileSize,
                                const Rect& renderRect) {
  return ResolveCellFallback(coverages, scales, nullptr, zoomScale, grid.first, grid.second,
                             tileSize, renderRect, nullptr, nullptr, true);
}

struct RefineCandidate {
  size_t coverageIndex = 0;
  int tileX = 0;
  int tileY = 0;
};

static bool CompareRefineCandidate(const RefineCandidate& a, const RefineCandidate& b) {
  return a.coverageIndex > b.coverageIndex;
}

// Returns true if the raster scale is the raster scale of a level inside the fallback window that
// starts at baseLevel and holds levelCount levels.
static bool IsFallbackScale(float rasterScale, int baseLevel, int levelCount) {
  int level = 0;
  if (!IsTileLevelScale(rasterScale, &level)) {
    return false;
  }
  return level >= baseLevel && level < baseLevel + levelCount;
}

// Returns true if every cell of the rect has a tile or a blank mark at the given raster scale.
static bool CoversRect(const TilePool& tilePool, const BlankTileSet& blankTiles, float rasterScale,
                       int tileSize, const Rect& rect) {
  if (rect.isEmpty()) {
    return true;
  }
  auto range = GetTileRange(rect, tileSize);
  for (auto tileY = range.startY; tileY < range.startY + range.countY; ++tileY) {
    for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
      TileKey key = {tileX, tileY, rasterScale};
      auto tile = tilePool.find(key);
      if ((tile == nullptr || !tile->drawn) && !blankTiles.contains(key)) {
        return false;
      }
    }
  }
  return true;
}

// Returns the cell rect of a rasterization grid, clipped to the viewport.
static Rect GetClippedGridRect(const std::pair<int, int>& grid, int tileSize,
                               const Rect& clipRect) {
  auto rect = Rect::MakeXYWH(grid.first * tileSize, grid.second * tileSize, tileSize, tileSize);
  rect.intersect(clipRect);
  return rect;
}

// Returns how many viewport cells of the given size the width x height surface needs, with a margin
// of one cell on every side.
static size_t CountViewportTiles(int width, int height, float tileSize) {
  auto countX = static_cast<size_t>(FloatCeilToInt(static_cast<float>(width) / tileSize) + 2);
  auto countY = static_cast<size_t>(FloatCeilToInt(static_cast<float>(height) / tileSize) + 2);
  return countX * countY;
}

static bool IntersectsAnyRect(const Rect& rect, const std::vector<Rect>& rects) {
  for (auto& other : rects) {
    if (Rect::Intersects(rect, other)) {
      return true;
    }
  }
  return false;
}

static std::vector<std::shared_ptr<Tile>> GetTilesUnderRect(const TilePool* tilePool,
                                                            float rasterScale, int tileSize,
                                                            const Rect& rect, bool* continuous) {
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
        if (tile != nullptr && tile->drawn) {
          tiles.push_back(std::move(tile));
        }
      }
    }
  } else {
    for (auto& key : tilePool->keys()) {
      if (key.rasterScale == rasterScale && key.tileX >= startX && key.tileX < endX &&
          key.tileY >= startY && key.tileY < endY) {
        auto tile = tilePool->find(key);
        if (tile != nullptr && tile->drawn) {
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

static void GetAtlasTileGrid(int tileCount, int* countX, int* countY) {
  *countX = FloatCeilToInt(sqrtf(static_cast<float>(tileCount)));
  *countY = FloatCeilToInt(static_cast<float>(tileCount) / static_cast<float>(*countX));
}

DisplayList::DisplayList()
    : _root(RootLayer::Make()), tilePool(std::make_unique<TilePool>()),
      blankTiles(std::make_unique<BlankTileSet>()) {
  _root->_root = _root.get();
}

DisplayList::~DisplayList() {
  resetCaches();
}

Layer* DisplayList::root() const {
  return _root.get();
}

float DisplayList::zoomScale() const {
  return ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision);
}

void DisplayList::setZoomScale(float zoomScale) {
  auto zoomScaleInt = ToZoomScaleInt(zoomScale, _zoomScalePrecision);
  if (_zoomScaleInt == zoomScaleInt) {
    return;
  }
  _hasContentChanged = true;
  _zoomScaleInt = zoomScaleInt;
}

void DisplayList::setZoomScalePrecision(int precision) {
  if (precision < 1) {
    precision = 1;
  }
  if (_zoomScalePrecision == precision) {
    return;
  }
  auto oldPrecision = _zoomScalePrecision;
  _zoomScalePrecision = precision;
  _zoomScaleInt = ChangeZoomScalePrecision(_zoomScaleInt, oldPrecision, precision);
  _minFallbackScaleInt = ChangeZoomScalePrecision(_minFallbackScaleInt, oldPrecision, precision);
  lastZoomScaleInt = ChangeZoomScalePrecision(lastZoomScaleInt, oldPrecision, precision);
  // Tile keys and cached surfaces depend on the quantized zoom scale, which the new precision may
  // change by a fraction of the old step.
  resetCaches();
  _hasContentChanged = true;
}

float DisplayList::minFallbackScale() const {
  return ToZoomScaleFloat(_minFallbackScaleInt, _zoomScalePrecision);
}

void DisplayList::setMinFallbackScale(float scale) {
  int64_t value = 0;
  if (std::isfinite(scale) && scale > 0.0f) {
    const auto precision = static_cast<double>(_zoomScalePrecision);
    const auto magnitude = scale < 1.0f ? precision / static_cast<double>(scale)
                                        : precision * static_cast<double>(scale);
    // 2^63 is the first double past int64_t::max(), so compare before rounding.
    constexpr double INT64_MAX_EXCLUSIVE = 9223372036854775808.0;
    const auto rounded = magnitude + 0.5 >= INT64_MAX_EXCLUSIVE
                             ? std::numeric_limits<int64_t>::max()
                             : static_cast<int64_t>(magnitude + 0.5);
    value = scale < 1.0f ? -rounded : rounded;
  }
  if (_minFallbackScaleInt == value) {
    return;
  }
  _minFallbackScaleInt = value;
  _hasContentChanged = true;
}

void DisplayList::setContentOffset(float offsetX, float offsetY) {
  // Round to integer pixels to avoid subpixel positioning artifacts.
  offsetX = roundf(offsetX);
  offsetY = roundf(offsetY);
  if (offsetX == _contentOffset.x && offsetY == _contentOffset.y) {
    return;
  }
  _hasContentChanged = true;
  _contentOffset.x = offsetX;
  _contentOffset.y = offsetY;
}

void DisplayList::setRenderMode(RenderMode renderMode) {
  if (_renderMode == renderMode) {
    return;
  }
  if (_renderMode != RenderMode::Direct) {
    resetCaches();
  }
  hasZoomBlurTiles = false;
  _renderMode = renderMode;
}

void DisplayList::setTileSize(int tileSize) {
  if (tileSize < MIN_TILE_SIZE) {
    tileSize = MIN_TILE_SIZE;
  }
  if (tileSize > MAX_TILE_SIZE) {
    tileSize = MAX_TILE_SIZE;
  }
  if (tileSize & (tileSize - 1)) {
    // Ensure tileSize is a power of two.
    tileSize = 1 << static_cast<int>(std::log2(tileSize));
  }
  if (_tileSize == tileSize) {
    return;
  }
  _tileSize = tileSize;
  if (_renderMode == RenderMode::Tiled) {
    resetCaches();
  }
}

void DisplayList::setMaxTileCount(int count) {
  if (count < 0) {
    count = 0;
  }
  if (_maxTileCount == count) {
    return;
  }
  const auto previousCount = _maxTileCount;
  _maxTileCount = count;
  // The capacity is computed from the surface, so the next frame recomputes it with the limit.
  totalTileCount = 0;
  if (_renderMode == RenderMode::Tiled && count > 0 &&
      (previousCount == 0 || count < previousCount) &&
      (!surfaceCaches.empty() || tilePool->size() > 0)) {
    resetCaches();
    _hasContentChanged = true;
  }
}

void DisplayList::setBackgroundColor(const Color& color) {
  if (_backgroundColor == color) {
    return;
  }
  _backgroundColor = color;
  _root->invalidateContent();
  resetCaches();
}

void DisplayList::setSubtreeCacheMaxSize(int maxSize) {
  if (maxSize < 0) {
    maxSize = 0;
  }
  _subtreeCacheMaxSize = maxSize;
}

void DisplayList::showDirtyRegions(bool show) {
  if (_showDirtyRegions == show) {
    return;
  }
  _showDirtyRegions = show;
  if (!_showDirtyRegions) {
    lastDirtyRegions = {};
  }
}

bool DisplayList::hasContentChanged() const {
  const bool hasTileWork = _zoomScaleInt != 0 && (hasZoomBlurTiles || !pendingExactRedraws.empty());
  if (_hasContentChanged || hasTileWork || _root->bitFields.dirtyDescendents) {
    return true;
  }
  if (!_showDirtyRegions) {
    return false;
  }
  for (auto& regions : lastDirtyRegions) {
    if (!regions.empty()) {
      return true;
    }
  }
  return false;
}

void DisplayList::render(Surface* surface, bool autoClear) {
  if (!surface) {
    return;
  }
  _hasContentChanged = false;
  auto dirtyRegions = _root->updateDirtyRegions();
  if (_zoomScaleInt == 0) {
    if (autoClear) {
      auto canvas = surface->getCanvas();
      canvas->clear();
    }
    return;
  }
  switch (_renderMode) {
    case RenderMode::Direct:
      dirtyRegions = renderDirect(surface, autoClear);
      break;
    case RenderMode::Partial:
      dirtyRegions = renderPartial(surface, autoClear, dirtyRegions);
      break;
    case RenderMode::Tiled:
      dirtyRegions = renderTiled(surface, autoClear, dirtyRegions);
      break;
  }
  if (_showDirtyRegions) {
    renderDirtyRegions(surface->getCanvas(), std::move(dirtyRegions));
  }
  _root->updateStaticSubtreeFlags();
}

std::vector<Rect> DisplayList::renderDirect(Surface* surface, bool autoClear) const {
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  std::unique_ptr<CrossPassCache> crossPassCache = nullptr;
  if (_root->hasBackgroundStyle(1.0f)) {
    crossPassCache = captureBackgrounds(surface, {surfaceRect}, getViewMatrix());
  }
  drawRootLayer(surface, surfaceRect, getViewMatrix(), autoClear, crossPassCache.get(), false);
  return {Rect::MakeEmpty()};
}

static std::vector<Rect> MapDirtyRegions(const std::vector<Rect>& dirtyRegions,
                                         const Matrix& viewMatrix, bool decompose = false,
                                         const Rect* clipRect = nullptr) {
  std::vector<Rect> dirtyRects = {};
  dirtyRects.reserve(dirtyRegions.size());
  for (auto& region : dirtyRegions) {
    auto dirtyRect = viewMatrix.mapRect(region);
    if (dirtyRect.isEmpty()) {
      continue;
    }
    // Expand by 0.5 pixels to preserve antialiasing results.
    dirtyRect.outset(DIRTY_REGION_ANTIALIAS_MARGIN, DIRTY_REGION_ANTIALIAS_MARGIN);
    // Snap to pixel boundaries to avoid subpixel clipping artifacts.
    dirtyRect.roundOut();
    if (!clipRect || dirtyRect.intersect(*clipRect)) {
      dirtyRects.push_back(dirtyRect);
    }
  }
  if (decompose) {
    DecomposeRects(dirtyRects.data(), dirtyRects.size());
  }
  return dirtyRects;
}

// Returns the viewport rectangle in zoom space, i.e. the surface rect before the content offset
// is applied.
static Rect GetViewportRect(const Surface* surface, const Point& contentOffset) {
  auto rect = Rect::MakeWH(surface->width(), surface->height());
  rect.offset(-contentOffset.x, -contentOffset.y);
  return rect;
}

/**
 * Returns the part of the viewport that lies under the content, in the zoomed grid. Only the cells
 * inside it get a tile, so the viewport outside the content never counts as a hole.
 */
static Rect GetVisibleContentRect(const Rect& viewportRect, const Rect& renderBounds,
                                  float zoomScale) {
  auto contentRect = renderBounds;
  contentRect.scale(zoomScale, zoomScale);
  contentRect.roundOut();
  if (!contentRect.intersect(viewportRect)) {
    contentRect.setEmpty();
  }
  return contentRect;
}
std::vector<Rect> DisplayList::renderPartial(Surface* surface, bool autoClear,
                                             const std::vector<Rect>& dirtyRegions) {
  auto context = surface->getContext();
  bool cacheChanged = false;
  auto partialCache = surfaceCaches.empty() ? nullptr : surfaceCaches.front();
  if (partialCache == nullptr || partialCache->getContext() != context ||
      partialCache->width() != surface->width() || partialCache->height() != surface->height() ||
      !ColorSpace::Equals(partialCache->colorSpace().get(), surface->colorSpace().get())) {
    surfaceCaches.clear();
    partialCache = Surface::Make(context, surface->width(), surface->height(), ColorType::RGBA_8888,
                                 1, false, surface->renderFlags(), surface->colorSpace());
    if (partialCache == nullptr) {
      LOGE("DisplayList::renderPartial: Failed to create partial cache surface.");
      return renderDirect(surface, autoClear);
    }
    surfaceCaches.push_back(partialCache);
    cacheChanged = true;
  }
  auto viewMatrix = getViewMatrix();
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  std::vector<Rect> renderRects = {};
  if (cacheChanged || lastZoomScaleInt != _zoomScaleInt || lastContentOffset != _contentOffset) {
    renderRects = {surfaceRect};
    lastZoomScaleInt = _zoomScaleInt;
    lastContentOffset = _contentOffset;
  } else {
    renderRects = MapDirtyRegions(dirtyRegions, viewMatrix, true, &surfaceRect);
  }
  // Pass the full rect list so each replay is scoped to a single rect; otherwise Layers in the
  // gaps between scattered dirty regions get skipped.
  std::unique_ptr<CrossPassCache> crossPassCache = nullptr;
  if (_root->hasBackgroundStyle(1.0f)) {
    crossPassCache = captureBackgrounds(surface, renderRects, viewMatrix);
  }
  auto canvas = surface->getCanvas();
  for (auto& drawRect : renderRects) {
    drawRootLayer(partialCache.get(), drawRect, viewMatrix, true, crossPassCache.get(), false);
  }
  AutoCanvasRestore restore(canvas);
  canvas->resetMatrix();
  Paint paint = {};
  paint.setAntiAlias(false);
  if (autoClear) {
    paint.setBlendMode(BlendMode::Src);
  }
  static SamplingOptions sampling(FilterMode::Nearest);
  canvas->drawImage(partialCache->makeImageSnapshot(), sampling, &paint);
  return renderRects;
}

std::vector<Rect> DisplayList::renderTiled(Surface* surface, bool autoClear,
                                           const std::vector<Rect>& dirtyRegions) {
  if (!surfaceCaches.empty() && (surfaceCaches.front()->getContext() != surface->getContext() ||
                                 !ColorSpace::Equals(surfaceCaches.front()->colorSpace().get(),
                                                     surface->colorSpace().get()))) {
    resetCaches();
  }
  checkTileCount(surface);
  if (lastZoomScaleInt != _zoomScaleInt) {
    blankTiles->dropStaleScales(ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision));
  }
  auto zoomScale = ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision);
  const auto dirtyRects = dirtyRegions.empty()
                              ? std::vector<Rect>{}
                              : MapDirtyRegions(dirtyRegions, Matrix::MakeScale(zoomScale), true);
  auto tileTasks =
      invalidateTiles(dirtyRegions, dirtyRects, GetViewportRect(surface, _contentOffset));
  if (!pendingExactRedraws.empty()) {
    auto pending = std::move(pendingExactRedraws);
    pendingExactRedraws.clear();
    auto pendingRect = GetViewportRect(surface, _contentOffset);
    pendingRect = GetVisibleContentRect(pendingRect, _root->renderBounds, zoomScale);
    for (auto& entry : pending) {
      auto tile = entry.tile;
      if (tile == nullptr ||
          tilePool->find({tile->tileX, tile->tileY, entry.rasterScale}) != tile) {
        continue;
      }
      auto visible = false;
      if (!pendingRect.isEmpty() && zoomScale > 0.0f) {
        auto scaledRect = pendingRect;
        auto ratio = entry.rasterScale / zoomScale;
        scaledRect.scale(ratio, ratio);
        scaledRect.roundOut();
        visible = Rect::Intersects(tile->getTileRect(_tileSize), scaledRect);
      }
      if (!visible) {
        auto referenced = false;
        for (const auto& task : tileTasks) {
          if (TaskReferencesTile(task, tile)) {
            referenced = true;
            break;
          }
        }
        if (!referenced) {
          if (auto recycled = tilePool->erase({tile->tileX, tile->tileY, entry.rasterScale})) {
            emptyTiles.push_back(std::move(recycled));
          }
          continue;
        }
      }
      if (HasQueuedTileTask(tileTasks, tile, entry.rasterScale, false)) {
        continue;
      }
      for (auto it = tileTasks.begin(); it != tileTasks.end();) {
        if (!it->coversTiles() && it->getTiles().size() == 1 && it->getTiles().front() == tile) {
          it = tileTasks.erase(it);
        } else {
          ++it;
        }
      }
      tileTasks.emplace_back(tile, _tileSize, entry.rasterScale);
    }
  }
  std::vector<Rect> skippedRects = {};
  auto screenTasks = collectScreenTasks(surface, dirtyRects, &tileTasks, &skippedRects);
  // Skipped rects must keep the tiled path; only fall back when both are empty.
  if (screenTasks.empty() && skippedRects.empty()) {
    recycleCurrentTileTasks(tileTasks);
    return renderDirect(surface, autoClear);
  }

  const double budgetUs = _tileTimeBudget > 0.0f ? static_cast<double>(_tileTimeBudget) : 0.0;
  const bool hasBackgroundStyle = _root->hasBackgroundStyle(1.0f);
  const auto frameFootprints = budgetUs > 0.0 && hasBackgroundStyle
                                   ? collectFrameFootprints(tileTasks)
                                   : std::vector<BackgroundFootprint>{};
  const auto budgetStart = std::chrono::steady_clock::now();
  std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>> scaleCaptures = {};
  if (hasBackgroundStyle) {
    std::vector<std::pair<float, std::vector<size_t>>> groups = {};
    for (size_t i = 0; i < tileTasks.size(); ++i) {
      if (tileTasks[i].optional() && budgetUs > 0.0) {
        continue;
      }
      auto found = false;
      for (auto& group : groups) {
        if (group.first == tileTasks[i].rasterScale()) {
          group.second.push_back(i);
          found = true;
          break;
        }
      }
      if (!found) {
        groups.push_back({tileTasks[i].rasterScale(), {i}});
      }
    }
    for (auto& group : groups) {
      auto cache = captureTaskBackgrounds(surface, tileTasks, group.second, group.first);
      scaleCaptures.push_back({group.first, std::move(cache)});
    }
  }
  std::vector<std::pair<float, CrossPassCache*>> captureLookup = {};
  for (auto& scaleCapture : scaleCaptures) {
    captureLookup.push_back({scaleCapture.first, scaleCapture.second.get()});
  }
  std::vector<DrawTask> droppedTasks = {};
  auto drawnDirtyRects =
      drawTileTasks(tileTasks, surface, zoomScale, budgetUs, budgetStart, captureLookup,
                    &droppedTasks, hasBackgroundStyle, frameFootprints);
  if (!droppedTasks.empty()) {
    recycleCurrentTileTasks(droppedTasks);
    auto onlyBase = true;
    for (const auto& task : droppedTasks) {
      if (!task.isBase()) {
        onlyBase = false;
        break;
      }
    }
    if (!onlyBase || _maxTilesRefinedPerFrame > 0) {
      hasZoomBlurTiles = true;
    }
    skippedRects.clear();
    screenTasks = assembleScreenTasks(surface, &skippedRects);
  }
  drawScreenTasks(std::move(screenTasks), std::move(skippedRects), surface, autoClear);
  return drawnDirtyRects;
}

std::unique_ptr<CrossPassCache> DisplayList::captureTaskBackgrounds(
    Surface* surface, const std::vector<DrawTask>& tileTasks,
    const std::vector<size_t>& taskIndices, float rasterScale) const {
  if (FloatNearlyZero(rasterScale)) {
    return nullptr;
  }
  // A capture serves tiles of one raster scale, so a tile is captured with the density it is drawn
  // with.
  auto viewMatrix = Matrix::MakeScale(rasterScale);
  // One capture serves every tile of this group: the capturer culls the layers no background style
  // samples inside the rects it covers, so a capture spanning more than the tiles that need it costs
  // the surface, not the drawing.
  std::vector<Rect> taskRects = {};
  taskRects.reserve(taskIndices.size());
  for (auto index : taskIndices) {
    taskRects.push_back(tileTasks[index].tileRect());
  }
  auto cache = std::make_unique<CrossPassCache>();
  auto status = captureBackgroundsInto(surface, taskRects, viewMatrix, cache.get());
  if (status == BackgroundCaptureStatus::Failed) {
    return nullptr;
  }
  if (status == BackgroundCaptureStatus::Empty) {
    // No background style samples inside this group, so there is nothing to capture. The layer style
    // sources are still shared: the first task records each one and the others reuse it.
    CrossPassCache::ScaleCapture capture = {};
    capture.rasterScale = rasterScale;
    capture.snapshots = std::make_unique<BackgroundSnapshotMap>();
    capture.snapshots->styleSourceRects = makeStyleSourceRects(taskRects, viewMatrix);
    capture.snapshots->styleSourceScale = rasterScale;
    cache->appendCapture(std::move(capture));
  }
  return cache;
}

std::vector<Rect> DisplayList::drawTileTasks(
    const std::vector<DrawTask>& tileTasks, Surface* surface, float zoomScale, double budgetUs,
    std::chrono::steady_clock::time_point budgetStart,
    const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures,
    std::vector<DrawTask>* droppedTasks, bool hasBackgroundStyle,
    const std::vector<BackgroundFootprint>& frameFootprints) {
  std::vector<Rect> dirtyRects = {};
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  const bool budgetEnabled = budgetUs > 0.0;
  RenderBudget budget = {};
  bool borrowedCache = false;
  // Tasks that are always drawn go first, so optional ones never starve them. The optional tasks
  // go from the coarsest tree level to the grid, so the base tiles come before the refinements and
  // the screen sharpens evenly. The sort is stable, so the grid keeps its order by mouse distance.
  std::vector<size_t> order = {};
  order.reserve(tileTasks.size());
  std::vector<size_t> optionalOrder = {};
  for (size_t i = 0; i < tileTasks.size(); ++i) {
    (tileTasks[i].optional() ? optionalOrder : order).push_back(i);
  }
  std::stable_sort(optionalOrder.begin(), optionalOrder.end(),
                   OptionalTaskOrderComparator{&tileTasks});
  order.insert(order.end(), optionalOrder.begin(), optionalOrder.end());
  const bool starving = budgetStarveFrames >= BUDGET_STARVE_FRAMES;
  int otherPicked = 0;
  int otherDrawn = 0;
  int basePicked = 0;
  int baseDrawn = 0;
  bool forced = false;
  // A base tile that does not fit means the frame cannot afford more optional work: the tiles after
  // it, including the finer levels refining the cells it would have covered, are dropped as if the
  // budget were exceeded.
  bool spent = false;
  std::unique_ptr<CrossPassCache> optionalCapture = nullptr;
  float optionalCaptureScale = 0.0f;
  size_t optionalCaptureEnd = 0;
  for (size_t orderIndex = 0; orderIndex < order.size(); ++orderIndex) {
    auto taskIndex = order[orderIndex];
    const auto& task = tileTasks[taskIndex];
    auto rasterScale = task.rasterScale();
    size_t footprints = 0;
    if (task.optional()) {
      bool drop = false;
      if (task.isBase()) {
        basePicked++;
        if (spent) {
          drop = true;
        } else {
          if (budgetEnabled && hasBackgroundStyle && !FloatNearlyZero(rasterScale)) {
            footprints = footprintCountFor(task, frameFootprints);
          }
          drop = !BaseTaskFits(task.treeLevel(), footprints, budgetEnabled, budgetStart, budgetUs,
                               baseCostUs);
          if (drop && starving && !forced) {
            forced = true;
            drop = false;
            spent = true;
          } else {
            spent = drop;
          }
        }
      } else {
        otherPicked++;
        auto overBudget = spent || BudgetExceeded(budgetEnabled, budgetStart, budgetUs);
        if (!overBudget && budgetEnabled && hasBackgroundStyle && !FloatNearlyZero(rasterScale)) {
          footprints = footprintCountFor(task, frameFootprints);
          auto estimateUs = static_cast<double>(footprints) * CAPTURE_US_PER_FOOTPRINT;
          overBudget = ElapsedMicroseconds(budgetStart) + estimateUs > budgetUs;
        }
        if (overBudget) {
          if (otherDrawn > 0 || !starving || forced) {
            drop = true;
          } else {
            forced = true;
          }
        }
      }
      if (drop) {
        droppedTasks->push_back(task);
        continue;
      }
      if (task.isBase()) {
        baseDrawn++;
      } else {
        otherDrawn++;
      }
    }
    const auto startElapsed = task.isBase() ? ElapsedMicroseconds(budgetStart) : 0.0;
    CrossPassCache* capture = nullptr;
    if (task.optional() && budgetEnabled) {
      if (hasBackgroundStyle && !FloatNearlyZero(rasterScale)) {
        // Capture only after the budget admits the first task of a run. Consecutive optional tasks
        // of one scale share one capture, adding tiles while the union's estimated capture cost
        // fits the remaining budget so a tight budget does not pay for dropped tiles.
        const bool reusable = optionalCapture != nullptr && optionalCaptureScale == rasterScale &&
                              orderIndex < optionalCaptureEnd;
        if (!reusable) {
          auto groupIndices = std::vector<size_t>{order[orderIndex]};
          auto groupEnd = orderIndex + 1;
          auto groupRect = task.tileRect();
          auto groupViewMatrix = Matrix::MakeScale(rasterScale);
          auto inverseViewMatrix = Matrix::I();
          auto canEstimate = groupViewMatrix.invert(&inverseViewMatrix);
          const auto budgetLeftUs =
              static_cast<double>(budgetUs) - ElapsedMicroseconds(budgetStart);
          while (groupEnd < order.size()) {
            auto nextIndex = order[groupEnd];
            const auto& nextTask = tileTasks[nextIndex];
            if (!nextTask.optional() || nextTask.rasterScale() != rasterScale) {
              break;
            }
            auto candidateRect = groupRect;
            candidateRect.join(nextTask.tileRect());
            auto estimateUs = 0.0;
            if (canEstimate) {
              estimateUs = static_cast<double>(footprintCountForRect(
                               candidateRect, inverseViewMatrix, rasterScale, frameFootprints)) *
                           CAPTURE_US_PER_FOOTPRINT;
            }
            if (estimateUs > budgetLeftUs) {
              break;
            }
            groupRect = candidateRect;
            groupIndices.push_back(nextIndex);
            ++groupEnd;
          }
          optionalCapture = captureTaskBackgrounds(surface, tileTasks, groupIndices, rasterScale);
          optionalCaptureScale = rasterScale;
          optionalCaptureEnd = groupEnd;
        }
        capture = optionalCapture.get();
      }
    } else {
      for (auto& scaleCapture : scaleCaptures) {
        if (scaleCapture.first == rasterScale) {
          capture = scaleCapture.second;
          break;
        }
      }
    }
    budget.expired = BudgetExceeded(budgetEnabled, budgetStart, budgetUs);
    borrowedCache = false;
    // Required tasks always rasterize exact caches so they need no follow-up redraw. Only optional
    // tasks may borrow a nearby cache to stay in budget, and are redrawn exactly next frame.
    auto usesBudget = budgetEnabled && task.optional();
    auto hasContent = drawTileTask(task, capture, usesBudget ? &budget : nullptr,
                                   usesBudget ? &borrowedCache : nullptr);
    const bool borrowed = borrowedCache;
    // Only optional base tasks are gated by this measurement, so it must cover their capture too.
    if (task.isBase() && task.optional()) {
      const auto sampleUs = ElapsedMicroseconds(budgetStart) - startElapsed;
      auto measured = baseCostUs.find(task.treeLevel());
      if (measured == baseCostUs.end()) {
        baseCostUs[task.treeLevel()] = sampleUs;
      } else {
        measured->second = (measured->second + sampleUs) * 0.5;
      }
    }
    if (!hasContent && task.coversTiles()) {
      recycleBlankTiles(task);
    } else {
      for (const auto& tile : task.getTiles()) {
        tile->drawn = true;
        if (borrowed) {
          auto queued = false;
          for (auto& pending : pendingExactRedraws) {
            if (pending.tile == tile) {
              queued = true;
              break;
            }
          }
          if (!queued) {
            pendingExactRedraws.push_back({tile, rasterScale});
          }
        }
      }
    }
    // A task reports its tileRect in the raster grid of its own scale. Scale it to the zoom grid
    // first, then shift it by the content offset to reach surface pixels, which is where this frame
    // reports its dirty rects.
    auto dirtyRect = task.tileRect();
    auto displayScale = zoomScale / rasterScale;
    if (displayScale != 1.0f) {
      dirtyRect.scale(displayScale, displayScale);
    }
    dirtyRect.offset(_contentOffset.x, _contentOffset.y);
    if (dirtyRect.intersect(surfaceRect)) {
      dirtyRects.emplace_back(dirtyRect);
    }
  }
  if (budgetEnabled) {
    auto picked = basePicked + otherPicked;
    auto drawn = baseDrawn + otherDrawn;
    budgetStarveFrames = picked > 0 && drawn == 0 ? budgetStarveFrames + 1 : 0;
  } else {
    budgetStarveFrames = 0;
  }
  return dirtyRects;
}

size_t DisplayList::footprintCountFor(
    const DrawTask& task, const std::vector<BackgroundFootprint>& frameFootprints) const {
  auto rasterScale = task.rasterScale();
  if (frameFootprints.empty() || FloatNearlyZero(rasterScale)) {
    return 0;
  }
  auto viewMatrix = Matrix::MakeScale(rasterScale);
  Matrix inverse = Matrix::I();
  if (!viewMatrix.invert(&inverse)) {
    return 0;
  }
  return footprintCountForRect(task.tileRect(), inverse, rasterScale, frameFootprints);
}

size_t DisplayList::footprintCountForRect(
    const Rect& tileRect, const Matrix& inverseViewMatrix, float rasterScale,
    const std::vector<BackgroundFootprint>& footprints) const {
  if (footprints.empty() || FloatNearlyZero(rasterScale)) {
    return 0;
  }
  auto worldRect = MapZoomRectToWorld(tileRect, inverseViewMatrix);
  size_t count = 0;
  for (const auto& footprint : footprints) {
    if (!Rect::Intersects(worldRect, footprint.rect)) {
      continue;
    }
    if (HasVisibleOwnBackgroundStyle(footprint.layer, footprint.alpha,
                                     rasterScale * footprint.scale)) {
      count++;
    }
  }
  return count;
}

struct ScreenFallback {
  TilePool* tilePool = nullptr;
  const BlankTileSet* blankTiles = nullptr;
  float zoomScale = 1.0f;
  int tileSize = 0;
  Rect renderRect = {};
  std::vector<TreeLevelCoverage> coverages = {};
  std::vector<FallbackScale> scales = {};
  bool scalesReady = false;

  ScreenFallback(TilePool* pool, const BlankTileSet* blanks, float scale, int size,
                 const Rect& rect, int levelCount)
      : tilePool(pool), blankTiles(blanks), zoomScale(scale), tileSize(size), renderRect(rect) {
    if (levelCount > 0) {
      coverages =
          CollectTreeCoverages(tilePool, blankTiles, zoomScale, renderRect, tileSize, levelCount);
    }
  }

  const std::vector<FallbackScale>& getScales() {
    if (!scalesReady) {
      scales = CollectFallbackScales(tilePool, zoomScale, renderRect, tileSize, coverages);
      scalesReady = true;
    }
    return scales;
  }
};

static ScreenCellState DispatchScreenCell(TilePool* tilePool, const BlankTileSet* blankTiles,
                                          float zoomScale, int tileSize, const Rect& renderRect,
                                          const std::pair<int, int>& grid,
                                          std::vector<DrawTask>* screenTasks,
                                          std::vector<Rect>* skippedRects) {
  std::shared_ptr<Tile> tile = nullptr;
  auto state = ClassifyScreenCell(tilePool, blankTiles, zoomScale, grid.first, grid.second, &tile);
  if (state == ScreenCellState::Drawn) {
    screenTasks->emplace_back(tile, tileSize, tile->getTileRect(tileSize, &renderRect));
  } else if (state == ScreenCellState::Blank) {
    skippedRects->push_back(GetClippedGridRect(grid, tileSize, renderRect));
  }
  return state;
}

bool DisplayList::getScreenGridRange(const Surface* surface, float zoomScale, Rect* renderRect,
                                     int* startX, int* startY, int* endX, int* endY) const {
  *renderRect = GetVisibleContentRect(GetViewportRect(surface, _contentOffset), _root->renderBounds,
                                      zoomScale);
  if (renderRect->isEmpty()) {
    return false;
  }
  const auto tileSizeFloat = static_cast<float>(_tileSize);
  *startX = FloatFloorToInt(renderRect->left / tileSizeFloat);
  *startY = FloatFloorToInt(renderRect->top / tileSizeFloat);
  *endX = FloatCeilToInt(renderRect->right / tileSizeFloat);
  *endY = FloatCeilToInt(renderRect->bottom / tileSizeFloat);
  return *startX < *endX && *startY < *endY;
}

std::vector<DrawTask> DisplayList::assembleScreenTasks(const Surface* surface,
                                                       std::vector<Rect>* skippedRects) {
  auto zoomScale = ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision);
  auto renderRect = Rect::MakeEmpty();
  int startX = 0;
  int startY = 0;
  int endX = 0;
  int endY = 0;
  if (!getScreenGridRange(surface, zoomScale, &renderRect, &startX, &startY, &endX, &endY)) {
    return {};
  }
  auto levelCount = _tileUpdateMode != TileUpdateMode::Immediate ? fallbackLevelCount() : 0;
  ScreenFallback fallback(tilePool.get(), blankTiles.get(), zoomScale, _tileSize, renderRect,
                          levelCount);
  auto grids = GenerateGridTiles(startX, endX, startY, endY);
  std::vector<DrawTask> screenTasks = {};
  screenTasks.reserve(grids.size());
  for (const auto& grid : grids) {
    auto state = DispatchScreenCell(tilePool.get(), blankTiles.get(), zoomScale, _tileSize,
                                    renderRect, grid, &screenTasks, skippedRects);
    if (state == ScreenCellState::Pending || state == ScreenCellState::Missing) {
      AppendCellFallbackTasks(&fallback.coverages, fallback.getScales(), tilePool.get(), zoomScale,
                              grid.first, grid.second, _tileSize, renderRect, &screenTasks,
                              skippedRects);
    }
  }
  return screenTasks;
}

void DisplayList::checkTileCount(Surface* renderSurface) {
  DEBUG_ASSERT(renderSurface != nullptr);
  auto width = renderSurface->width();
  auto height = renderSurface->height();
  if (totalTileCount > 0 && width == lastViewportWidth && height == lastViewportHeight) {
    return;
  }
  lastViewportWidth = width;
  lastViewportHeight = height;
  auto tileSize = static_cast<float>(_tileSize);
  // A tree tile of the viewport's level covers more than half a tile size on screen.
  auto treeTiles = CountViewportTiles(width, height, tileSize * 0.5f);
  auto gridTiles = CountViewportTiles(width, height, tileSize);
  // Immediate keeps no fallback level, so reserving room for the tree levels there only lets the
  // grid grow into slots nothing will ever use.
  auto keepsFallbacks = _tileUpdateMode != TileUpdateMode::Immediate;
  auto total = keepsFallbacks ? 2 * treeTiles + gridTiles : gridTiles;
  auto maxTilesPerAtlas = static_cast<size_t>(getMaxTileCountPerAtlas(renderSurface->getContext()));
  if (maxTilesPerAtlas > 0) {
    auto atlasCount = (total + maxTilesPerAtlas - 1) / maxTilesPerAtlas;
    total = atlasCount * maxTilesPerAtlas;
  }
  if (_maxTileCount > 0 && maxTilesPerAtlas > 0) {
    // Atlases are whole, so the limit is rounded down to them before it caps the capacity.
    auto cap = static_cast<size_t>(_maxTileCount) / maxTilesPerAtlas * maxTilesPerAtlas;
    // A limit below the grid demand would leave cells without a tile, so the viewport wins.
    total = std::max(std::min(total, cap), gridTiles);
  }
  totalTileCount = static_cast<int>(total);
  // The grid is what draws this frame, so the fallback levels only get the slots it does not need.
  // The pool does not split the slots any further: whatever the current frame needs is touched and
  // held before it allocates, so eviction only reaches the tiles it does not need.
  auto gridDemand = std::min(gridTiles, total);
  treeLevelCount = keepsFallbacks ? ComputeTreeLevelCount(total, gridDemand, treeTiles) : 0;
  // Immediate keeps no fallback level by design, so only the modes that want them report a pool
  // too small to hold them.
  if (keepsFallbacks && (gridTiles > total || treeLevelCount < MAX_TREE_LEVEL_COUNT)) {
    LOGI(
        "DisplayList::checkTileCount() %dx%d limits the pool to %zu tiles, %zu for the grid and "
        "%d fallback level(s).",
        width, height, total, gridDemand, treeLevelCount);
  }
  blankTiles->setMaxCount(BLANK_MARKS_PER_TILE * total);
}

std::vector<DrawTask> DisplayList::invalidateTiles(const std::vector<Rect>& dirtyRegions,
                                                   const std::vector<Rect>& dirtyRects,
                                                   const Rect& viewportRect) {
  if (dirtyRegions.empty()) {
    return {};
  }
  std::vector<DrawTask> tileTasks = {};
  invalidateCachedTiles(dirtyRegions, dirtyRects, viewportRect, &tileTasks);
  invalidateBlankTiles(dirtyRegions);
  return tileTasks;
}

void DisplayList::invalidateBlankTiles(const std::vector<Rect>& dirtyRegions) {
  if (blankTiles->size() == 0) {
    return;
  }
  for (auto rasterScale : blankTiles->scales()) {
    for (auto& dirtyRect : MapDirtyRegions(dirtyRegions, Matrix::MakeScale(rasterScale))) {
      blankTiles->eraseUnderRect(rasterScale, dirtyRect, _tileSize);
    }
  }
}

void DisplayList::invalidateCachedTiles(const std::vector<Rect>& dirtyRegions,
                                        const std::vector<Rect>& dirtyRects,
                                        const Rect& viewportRect,
                                        std::vector<DrawTask>* tileTasks) {
  auto zoomScale = ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision);
  for (auto& dirtyRect : dirtyRects) {
    bool continuous = false;
    auto tiles = GetTilesUnderRect(tilePool.get(), zoomScale, _tileSize, dirtyRect, &continuous);
    if (continuous && viewportRect.contains(dirtyRect)) {
      // A patch that covers whole tiles can be judged blank like a full rasterization, though the
      // task itself decides that from the area it covers.
      DrawTask task(std::move(tiles), _tileSize, zoomScale, dirtyRect);
      tileTasks->push_back(std::move(task));
      continue;
    }
    for (auto& tile : tiles) {
      auto tileRect = tile->getTileRect(_tileSize);
      if (!Rect::Intersects(tileRect, viewportRect)) {
        // Dirty content outside the viewport only invalidates the tile: rasterizing it now would
        // touch pixels nobody sees, while keeping it would leave stale content behind for the next
        // time it scrolls back into view.
        if (auto recycled = tilePool->erase({tile->tileX, tile->tileY, zoomScale})) {
          emptyTiles.push_back(std::move(recycled));
        }
        continue;
      }
      auto drawRect = tileRect;
      // The unclipped dirty rect is used here so that a tile straddling the viewport edge does not
      // keep stale pixels in the part outside the viewport.
      if (drawRect.intersect(dirtyRect)) {
        DrawTask task(tile, _tileSize, zoomScale, drawRect);
        tileTasks->push_back(std::move(task));
      }
    }
  }
  // A tile still waiting for its first rasterization is not returned by the query above, so a dirty
  // region over it has to promote the full redraw to mandatory explicitly. Walking the pool's keys
  // instead of the cells of each dirty rect keeps a huge dirty region from turning into millions of
  // lookups when only a few tiles exist.
  for (auto& key : tilePool->keys()) {
    if (key.rasterScale != zoomScale) {
      continue;
    }
    auto tile = tilePool->find(key);
    if (tile == nullptr || tile->drawn) {
      continue;
    }
    auto tileRect = tile->getTileRect(_tileSize);
    if (!Rect::Intersects(tileRect, viewportRect) || !IntersectsAnyRect(tileRect, dirtyRects)) {
      continue;
    }
    if (HasQueuedTileTask(*tileTasks, tile, zoomScale, true)) {
      continue;
    }
    tile->rasterized = true;
    DrawTask task(tile, _tileSize, zoomScale);
    tileTasks->push_back(std::move(task));
  }
  if (tilePool->size() == 0) {
    return;
  }
  // A scale other than the current one is a fallback level or a kept scale of an earlier zoom. It
  // is invisible while the current scale covers every cell of the viewport, so a dirty region can
  // drop it there: the finer levels are rebuilt by the chain top-up, and a kept scale waits for a
  // zoom to show it again. While the current scale still has holes, the uncovered cells show a
  // level inside the fallback window, which can be finer than the coarsest one when that one only
  // covers part of the viewport or has not been rasterized, so every level of the window that
  // reaches the viewport is patched in place instead. A tile of a kept scale is dropped whatever
  // the frame shows: rasterizing it again costs a tile at nearly the current scale, and the cell
  // shows the background only until its exact tile fills in.
  auto currentCoversViewport =
      CoversRect(*tilePool, *blankTiles, zoomScale, _tileSize,
                 GetVisibleContentRect(viewportRect, _root->renderBounds, zoomScale));
  auto baseLevel = GetTileLevel(zoomScale);
  const auto fallbackLevels = fallbackLevelCount();
  struct ScaleDirtyRects {
    std::vector<Rect> dirtyRects = {};
    Rect viewportRect = {};
  };
  std::unordered_map<float, ScaleDirtyRects> rectsByScale = {};
  std::vector<TileKey> dirtyKeys = {};
  for (auto& key : tilePool->keys()) {
    if (key.rasterScale == zoomScale) {
      continue;
    }
    auto result = rectsByScale.find(key.rasterScale);
    if (result == rectsByScale.end()) {
      ScaleDirtyRects rects = {};
      rects.dirtyRects = MapDirtyRegions(dirtyRegions, Matrix::MakeScale(key.rasterScale));
      rects.viewportRect = viewportRect;
      rects.viewportRect.scale(key.rasterScale / zoomScale, key.rasterScale / zoomScale);
      result = rectsByScale.emplace(key.rasterScale, std::move(rects)).first;
    }
    auto tileRect =
        Rect::MakeXYWH(key.tileX * _tileSize, key.tileY * _tileSize, _tileSize, _tileSize);
    auto& rects = result->second;
    if (!IntersectsAnyRect(tileRect, rects.dirtyRects)) {
      continue;
    }
    auto isShown =
        !currentCoversViewport && IsFallbackScale(key.rasterScale, baseLevel, fallbackLevels);
    if (!isShown || !Rect::Intersects(tileRect, rects.viewportRect)) {
      dirtyKeys.push_back(key);
      continue;
    }
    auto tile = tilePool->find(key);
    if (tile == nullptr || !tile->drawn) {
      continue;
    }
    for (auto& dirtyRect : rects.dirtyRects) {
      auto drawRect = tileRect;
      if (drawRect.intersect(dirtyRect)) {
        DrawTask task(tile, _tileSize, key.rasterScale, drawRect);
        tileTasks->push_back(std::move(task));
      }
    }
  }
  for (auto& key : dirtyKeys) {
    if (auto recycled = tilePool->erase(key)) {
      emptyTiles.push_back(std::move(recycled));
    }
  }
}

void DisplayList::recycleCurrentTileTasks(const std::vector<DrawTask>& tileTasks) {
  for (auto& task : tileTasks) {
    for (auto& tile : task.getTiles()) {
      if (auto recycled = tilePool->erase({tile->tileX, tile->tileY, task.rasterScale()})) {
        emptyTiles.push_back(std::move(recycled));
      }
    }
  }
}

void DisplayList::recycleBlankTiles(const DrawTask& task) {
  auto zoomScale = ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision);
  for (auto& tile : task.getTiles()) {
    TileKey key = {tile->tileX, tile->tileY, task.rasterScale()};
    if (tilePool->erase(key) == nullptr) {
      continue;
    }
    // The slot stays valid for the rest of this frame: it is only rewritten when a later frame
    // takes it from the free list.
    emptyTiles.push_back(tile);
    blankTiles->insert(key, zoomScale);
  }
}

std::vector<DrawTask> DisplayList::collectScreenTasks(const Surface* surface,
                                                      const std::vector<Rect>& dirtyRects,
                                                      std::vector<DrawTask>* tileTasks,
                                                      std::vector<Rect>* skippedRects) {
  auto refineBudget = std::max(_maxTilesRefinedPerFrame, 0);
  const auto fallbackLevels = fallbackLevelCount();
  // Without any fallback level the pool cannot hold, a missing cell has nothing to show, so the
  // frame rasterizes it right away instead of leaving the background exposed.
  const auto useFallback = _tileUpdateMode != TileUpdateMode::Immediate && fallbackLevels > 0;
  // Grid tiles drawn while the viewport moves are often stale by the next frame, so a moving
  // viewport spends the budget on tree tiles, which stay valid across zoom scales.
  const auto viewportChanged =
      lastContentOffset != _contentOffset || lastZoomScaleInt != _zoomScaleInt;
  const auto zoomingIn = _zoomScaleInt > lastZoomScaleInt;
  if (viewportChanged) {
    updateMousePosition();
    lastContentOffset = _contentOffset;
    lastZoomScaleInt = _zoomScaleInt;
  }
  hasZoomBlurTiles = false;
  auto zoomScale = ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision);
  auto renderRect = Rect::MakeEmpty();
  int startX = 0;
  int startY = 0;
  int endX = 0;
  int endY = 0;
  if (!getScreenGridRange(surface, zoomScale, &renderRect, &startX, &startY, &endX, &endY)) {
    return {};
  }

  std::vector<DrawTask> screenTasks = {};
  auto tileCount = static_cast<size_t>(endX - startX) * static_cast<size_t>(endY - startY);
  screenTasks.reserve(tileCount);
  // Every tile this frame needs is looked up, touched and held before the frame asks the pool for a
  // free slot. The pool evicts neither held tiles nor, as long as the capacity covers the demand,
  // the recently touched ones, which is what keeps the viewport safe without per-role quotas. Tiles
  // of an earlier zoom scale are only touched when a cell actually shows them, so a viewport with
  // many cached scales does not keep all of them alive and crowd out the new tiles. A new
  // allocation must not be added above this point.
  ScreenFallback fallback(tilePool.get(), blankTiles.get(), zoomScale, _tileSize, renderRect,
                          useFallback ? fallbackLevels : 0);
  auto& coverages = fallback.coverages;
  std::vector<std::pair<int, int>> missingGrids = {};
  missingGrids.reserve(tileCount);
  // A tile the pool lists but no task rasterized yet is drawn by the patch queued for it, so its
  // cell only needs something to show until then.
  std::vector<std::pair<int, int>> pendingGrids = {};
  auto sortedTiles = GetSortedTiles(startX, endX, startY, endY, _tileSize, mousePosition);
  for (const auto& grid : sortedTiles) {
    auto state = DispatchScreenCell(tilePool.get(), blankTiles.get(), zoomScale, _tileSize,
                                    renderRect, grid, &screenTasks, skippedRects);
    if (state == ScreenCellState::Pending) {
      pendingGrids.push_back(grid);
    } else if (state == ScreenCellState::Missing) {
      missingGrids.push_back(grid);
    }
  }

  std::vector<std::shared_ptr<Tile>> freeTiles = {};
  std::vector<std::pair<int, int>> dirtyGrids = {};
  std::vector<bool> mandatoryGrids = {};
  bool continuous = false;
  // A frame without any atlas has nothing to fall back on, so it goes straight to full resolution.
  if (missingGrids.size() == tileCount && (!useFallback || surfaceCaches.empty())) {
    freeTiles = createContinuousTiles(surface, endX - startX, endY - startY);
    continuous = !freeTiles.empty();
  }
  if (continuous) {
    dirtyGrids = GenerateGridTiles(startX, endX, startY, endY);
    // This frame fills the whole grid at once and leaves the fallback levels empty, so keep the loop
    // alive for the frames that prepare them. Without a budget they can never be filled.
    if (useFallback && _maxTilesRefinedPerFrame > 0) {
      hasZoomBlurTiles = true;
    }
  } else {
    dirtyGrids.reserve(missingGrids.size());
    std::vector<std::pair<int, int>> fallbackGrids = {};
    for (auto& grid : missingGrids) {
      auto gridRect = Rect::MakeXYWH(static_cast<float>(grid.first * _tileSize),
                                     static_cast<float>(grid.second * _tileSize),
                                     static_cast<float>(_tileSize), static_cast<float>(_tileSize));
      if (!dirtyRects.empty() && IntersectsAnyRect(gridRect, dirtyRects)) {
        dirtyGrids.push_back(grid);
        mandatoryGrids.push_back(true);
      } else if (!useFallback || (!viewportChanged && refineBudget > 0)) {
        if (useFallback) {
          refineBudget--;
        }
        dirtyGrids.push_back(grid);
        mandatoryGrids.push_back(false);
      } else {
        fallbackGrids.push_back(grid);
      }
    }
    // Free tiles may run short; keep the dirty cells first so those repairs are not dropped.
    {
      std::vector<std::pair<int, int>> orderedGrids = {};
      std::vector<bool> orderedMandatory = {};
      orderedGrids.reserve(dirtyGrids.size());
      orderedMandatory.reserve(dirtyGrids.size());
      for (int pass = 0; pass < 2; ++pass) {
        const auto wantsMandatory = pass == 0;
        for (size_t i = 0; i < dirtyGrids.size(); ++i) {
          if (mandatoryGrids[i] == wantsMandatory) {
            orderedGrids.push_back(dirtyGrids[i]);
            orderedMandatory.push_back(mandatoryGrids[i]);
          }
        }
      }
      dirtyGrids = std::move(orderedGrids);
      mandatoryGrids = std::move(orderedMandatory);
    }
    // This frame draws the last missing grid tiles, so nothing else is left to drive the loop; keep
    // it alive for the frame that tops up the fallback levels.
    if (useFallback && !missingGrids.empty() && dirtyGrids.size() == missingGrids.size()) {
      hasZoomBlurTiles = true;
    }
    if (!fallbackGrids.empty()) {
      const auto& fallbackScales = fallback.getScales();
      // A static frame only rasterizes while there is budget; without one these grids are selected
      // again on every frame and never rasterized, so they must not keep the loop alive.
      if (_maxTilesRefinedPerFrame > 0) {
        hasZoomBlurTiles = true;
      }
      std::vector<Rect> uncoveredRects = {};
      for (auto& grid : fallbackGrids) {
        auto gridRect = GetClippedGridRect(grid, _tileSize, renderRect);
        if (HasUncoveredSubCell(&coverages, fallbackScales, zoomScale, grid, _tileSize,
                                renderRect)) {
          uncoveredRects.push_back(gridRect);
        }
      }
      // Pass 1: cells with an uncovered sub-cell are rasterized with the coarsest level, because it
      // needs the fewest tiles: the cost of a tile is dominated by the layers it intersects rather
      // than by its area, and a large layer is drawn again for every tile it reaches. Smooth draws
      // all of them in this frame regardless of the budget, so a partially covered cell never
      // flashes the background; Fast spends the same budget it uses for pass 2.
      if (!uncoveredRects.empty()) {
        auto& coarsest = coverages.back();
        auto cells = CollectMissingTreeTiles(coarsest, uncoveredRects, _tileSize);
        if (_tileUpdateMode == TileUpdateMode::Fast) {
          if (cells.size() > static_cast<size_t>(refineBudget)) {
            cells.resize(static_cast<size_t>(refineBudget));
          }
          refineBudget -=
              static_cast<int>(rasterizeTreeTiles(surface, cells, &coarsest, tileTasks, true));
        } else {
          rasterizeTreeTiles(surface, cells, &coarsest, tileTasks, true, true);
        }
      }
      // Pass 2: the budget refines the displayed fallbacks one level at a time, coarse levels
      // first, so the screen sharpens evenly instead of one cell at a time.
      if (viewportChanged && refineBudget > 0) {
        std::vector<RefineCandidate> candidates = {};
        std::unordered_set<int64_t> requested = {};
        for (auto& grid : fallbackGrids) {
          auto gridRect = GetClippedGridRect(grid, _tileSize, renderRect);
          auto coverage = FindFinestCoverage(&coverages, gridRect, _tileSize);
          if (coverage == nullptr || coverage == &coverages.front()) {
            continue;
          }
          auto finerIndex = static_cast<size_t>(coverage - coverages.data()) - 1;
          auto& finer = coverages[finerIndex];
          auto range = GetTileRange(finer.toRaster(gridRect), _tileSize);
          for (auto tileY = range.startY; tileY < range.startY + range.countY; ++tileY) {
            for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
              auto packed = static_cast<int64_t>(finerIndex) << 48 |
                            static_cast<int64_t>(finer.indexOf(tileX, tileY));
              if (!finer.isCovered(tileX, tileY) && requested.insert(packed).second) {
                candidates.push_back({finerIndex, tileX, tileY});
              }
            }
          }
        }
        // Candidates are already sorted by distance to the mouse within each level.
        std::stable_sort(candidates.begin(), candidates.end(), CompareRefineCandidate);
        if (candidates.size() > static_cast<size_t>(refineBudget)) {
          candidates.resize(static_cast<size_t>(refineBudget));
        }
        std::vector<std::vector<std::pair<int, int>>> cellsByLevel(coverages.size());
        for (auto& candidate : candidates) {
          cellsByLevel[candidate.coverageIndex].emplace_back(candidate.tileX, candidate.tileY);
        }
        for (size_t i = 0; i < coverages.size(); ++i) {
          auto refined = rasterizeTreeTiles(surface, cellsByLevel[i], &coverages[i], tileTasks);
          refineBudget -= static_cast<int>(refined);
        }
      }
      // The passes above may have added tiles, so the coverage is queried again: the finest
      // complete level is displayed, cells it misses show a tile of an earlier scale, and the rest
      // fall back to the background.
      for (auto& grid : fallbackGrids) {
        AppendCellFallbackTasks(&coverages, fallbackScales, tilePool.get(), zoomScale, grid.first,
                                grid.second, _tileSize, renderRect, &screenTasks, skippedRects);
      }
    }
    // A pending cell has its exact tile queued for this frame, so it only needs something to show
    // until that tile lands; neither pass rasterizes a fallback level for it.
    for (auto& grid : pendingGrids) {
      AppendCellFallbackTasks(&coverages, fallback.getScales(), tilePool.get(), zoomScale,
                              grid.first, grid.second, _tileSize, renderRect, &screenTasks,
                              skippedRects);
    }
    // Every viewport cell has its exact tile, so the screen is sharp and the budget can top up the
    // coarser fallback levels. A zoom-in remaps them onto the coarser levels of the next frame;
    // without them that zoom has to rasterize a fallback level on the spot. A frame that already has
    // other tile work only reports what is left, so the loop keeps running until the levels are
    // full.
    if (useFallback) {
      DEBUG_ASSERT(coverages.size() == static_cast<size_t>(fallbackLevelCount()));
      const bool mayRefine = tileTasks->empty();
      const bool gridComplete = missingGrids.empty();
      // Once the grid is complete, the budget tops up the retained levels from the second coarsest
      // down to L. The coarsest level is left to pass 1, which draws it on the spot when a zoom
      // leaves cells uncovered.
      auto chainBudget = gridComplete ? std::max(_maxTilesRefinedPerFrame, 0) : 0;
      size_t chainRefined = 0;
      if (mayRefine) {
        // coverages[0] is L and the last entry is the coarsest retained level.
        for (int index = static_cast<int>(coverages.size()) - 2; index >= 0 && chainBudget > 0;
             --index) {
          auto& coverage = coverages[static_cast<size_t>(index)];
          auto cells = CollectMissingTreeTiles(coverage, {renderRect}, _tileSize);
          if (cells.empty()) {
            continue;
          }
          if (cells.size() > static_cast<size_t>(chainBudget)) {
            cells.resize(static_cast<size_t>(chainBudget));
          }
          auto refined = rasterizeTreeTiles(surface, cells, &coverage, tileTasks);
          chainBudget -= static_cast<int>(refined);
          chainRefined += refined;
        }
      }
      // Report the state left after this frame: a skipped frame still has to keep the loop alive,
      // and a frame that filled everything has to stop it. An incomplete grid has already kept the
      // loop alive, so only a complete one needs the scan.
      bool chainPending = false;
      if (gridComplete) {
        for (int index = static_cast<int>(coverages.size()) - 2; index >= 0; --index) {
          auto& coverage = coverages[static_cast<size_t>(index)];
          if (!CollectMissingTreeTiles(coverage, {renderRect}, _tileSize).empty()) {
            chainPending = true;
            break;
          }
        }
      }
      // Keep the loop alive only while it can make progress. A budget of 0 never refines, and a
      // pool too small for the levels hands out no tile at all, so a frame that refined nothing and
      // had no other tile work would repeat itself: neither may keep the loop running. A frame with
      // other tile work still reports the chain as pending, because the next frame can refine.
      if (chainPending && _maxTilesRefinedPerFrame > 0 && (chainRefined > 0 || !mayRefine)) {
        hasZoomBlurTiles = true;
      }
    }
    freeTiles = getFreeTiles(surface, dirtyGrids.size());
    if (freeTiles.size() < dirtyGrids.size()) {
      if (!useFallback) {
        emptyTiles.insert(emptyTiles.end(), freeTiles.begin(), freeTiles.end());
        LOGE("DisplayList::collectScreenTasks() Not enough free tiles available.");
        // A blank cell recorded above must not keep the frame on the tiled path, where nothing else
        // would be drawn. Clearing the list makes the caller fall back to a direct render.
        skippedRects->clear();
        return {};
      }
      // The next frame selects the remaining grids again, so they only need something to show now.
      // A frame that could not allocate any tile would repeat itself, so it must not ask for one.
      if (!freeTiles.empty()) {
        hasZoomBlurTiles = true;
      }
      const auto& fallbackScales = fallback.getScales();
      for (auto i = freeTiles.size(); i < dirtyGrids.size(); ++i) {
        AppendCellFallbackTasks(&coverages, fallbackScales, tilePool.get(), zoomScale,
                                dirtyGrids[i].first, dirtyGrids[i].second, _tileSize, renderRect,
                                &screenTasks, skippedRects);
      }
      dirtyGrids.resize(freeTiles.size());
      mandatoryGrids.resize(freeTiles.size());
    }
  }
  size_t tileIndex = 0;
  std::vector<std::shared_ptr<Tile>> taskTiles = {};
  taskTiles.reserve(dirtyGrids.size());
  for (auto& grid : dirtyGrids) {
    auto& tile = freeTiles[tileIndex++];
    tile->tileX = grid.first;
    tile->tileY = grid.second;
    taskTiles.push_back(tile);
    auto tileRect = tile->getTileRect(_tileSize, &renderRect);
    screenTasks.emplace_back(tile, _tileSize, tileRect);
    tilePool->insert({tile->tileX, tile->tileY, zoomScale}, tile);
  }
  if (continuous) {
    // If we have continuous tiles, we can draw a single rectangle for the entire area.
    auto drawRect = Rect::MakeXYWH(startX * _tileSize, startY * _tileSize,
                                   (endX - startX) * _tileSize, (endY - startY) * _tileSize);
    for (auto& tile : freeTiles) {
      tile->rasterized = true;
    }
    DrawTask task(std::move(freeTiles), _tileSize, zoomScale, drawRect);
    tileTasks->push_back(std::move(task));
  } else {
    for (size_t i = 0; i < taskTiles.size(); ++i) {
      auto& tile = taskTiles[i];
      tile->rasterized = true;
      DrawTask task(tile, _tileSize, zoomScale);
      // Without any fallback to show, a zoom-in has to draw the exact tiles or the cells keep the
      // background, so they bypass the budget in that case.
      task.setOptional(!(mandatoryGrids[i] || (zoomingIn && !useFallback)));
      tileTasks->push_back(std::move(task));
    }
  }
  return screenTasks;
}

int DisplayList::maxTreeLevel() const {
  if (_minFallbackScaleInt == 0) {
    return std::numeric_limits<int>::max();
  }
  // The coarsest level whose raster scale 2^-level is not below minFallbackScale().
  return GetTileLevel(ToZoomScaleFloat(_minFallbackScaleInt, _zoomScalePrecision));
}

int DisplayList::fallbackLevelCount() const {
  auto baseLevel = GetTileLevel(ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision));
  auto maxLevel = maxTreeLevel();
  if (maxLevel >= baseLevel + treeLevelCount) {
    return treeLevelCount;
  }
  return std::max(maxLevel - baseLevel + 1, 0);
}

size_t DisplayList::rasterizeTreeTiles(const Surface* surface,
                                       const std::vector<std::pair<int, int>>& cells,
                                       TreeLevelCoverage* coverage,
                                       std::vector<DrawTask>* tileTasks, bool base, bool required) {
  if (cells.empty()) {
    return 0;
  }
  // A cell the pool already lists holds a tile an earlier frame left undrawn. Drawing into that
  // tile must not add a second entry for its key: the pool keeps one entry per key and its LRU
  // list would hold the key twice.
  std::vector<std::pair<int, int>> newCells = {};
  newCells.reserve(cells.size());
  size_t rasterized = 0;
  for (const auto& cell : cells) {
    TileKey key = {cell.first, cell.second, coverage->rasterScale};
    auto existing = tilePool->find(key);
    if (existing == nullptr) {
      newCells.push_back(cell);
      continue;
    }
    coverage->tileAt(cell.first, cell.second) = existing;
    if (existing->rasterized) {
      // A task already owns this tile this frame, so rasterizing it again would only redraw it.
      continue;
    }
    existing->rasterized = true;
    DrawTask task(existing, _tileSize, coverage->rasterScale);
    task.setTreeLevel(coverage->level);
    task.setBase(base);
    task.setOptional(!required);
    tileTasks->push_back(std::move(task));
    ++rasterized;
  }
  auto treeTiles = getFreeTiles(surface, newCells.size());
  for (size_t i = 0; i < treeTiles.size(); ++i) {
    auto& tile = treeTiles[i];
    tile->tileX = newCells[i].first;
    tile->tileY = newCells[i].second;
    tilePool->insert({tile->tileX, tile->tileY, coverage->rasterScale}, tile);
    coverage->tileAt(tile->tileX, tile->tileY) = tile;
    tile->rasterized = true;
    DrawTask task(tile, _tileSize, coverage->rasterScale);
    task.setTreeLevel(coverage->level);
    task.setBase(base);
    task.setOptional(!required);
    tileTasks->push_back(std::move(task));
  }
  return rasterized + treeTiles.size();
}

std::vector<std::shared_ptr<Tile>> DisplayList::getFreeTiles(const Surface* renderSurface,
                                                             size_t tileCount) {
  std::vector<std::shared_ptr<Tile>> tiles = {};
  tiles.reserve(tileCount);
  while (emptyTiles.size() < tileCount && createEmptyTiles(renderSurface)) {
  }
  auto emptyCount = std::min(tileCount, emptyTiles.size());
  tiles.insert(tiles.end(), emptyTiles.end() - static_cast<std::ptrdiff_t>(emptyCount),
               emptyTiles.end());
  emptyTiles.resize(emptyTiles.size() - emptyCount);
  if (tiles.size() < tileCount) {
    // The pool only evicts once no free slot is left and the capacity is reached, so the tiles of
    // an earlier zoom scale stay as long as there is room for them. The tiles this frame needs are
    // held by its tasks and coverages, so they are never handed out here.
    auto evicted = tilePool->evict(tileCount - tiles.size());
    tiles.insert(tiles.end(), evicted.begin(), evicted.end());
  }
  for (auto& tile : tiles) {
    tile->rasterized = false;
    tile->drawn = false;
  }
  return tiles;
}

std::vector<std::shared_ptr<Tile>> DisplayList::createContinuousTiles(const Surface* renderSurface,
                                                                      int requestCountX,
                                                                      int requestCountY) {
  DEBUG_ASSERT(renderSurface != nullptr);
  auto context = renderSurface->getContext();
  auto tileCount = nextSurfaceTileCount(context);
  if (tileCount <= 0) {
    return {};
  }
  auto requestCount = requestCountX * requestCountY;
  if (tileCount < requestCount) {
    return {};
  }
  int countX = 0;
  int countY = 0;
  GetAtlasTileGrid(tileCount, &countX, &countY);
  if (countX < requestCountX) {
    countX = requestCountX;
    countY = FloatCeilToInt(static_cast<float>(tileCount) / static_cast<float>(countX));
  } else if (countY < requestCountY) {
    countY = requestCountY;
    countX = FloatCeilToInt(static_cast<float>(tileCount) / static_cast<float>(countY));
  }
  auto maxAtlasSize = std::min(context->gpu()->limits()->maxTextureDimension2D, MAX_ATLAS_SIZE);
  if (countX * _tileSize > maxAtlasSize || countY * _tileSize > maxAtlasSize) {
    return {};
  }
  auto surface =
      Surface::Make(context, countX * _tileSize, countY * _tileSize, ColorType::RGBA_8888, 1, false,
                    renderSurface->renderFlags(), renderSurface->colorSpace());
  if (surface == nullptr) {
    return {};
  }
  surfaceCaches.push_back(std::move(surface));
  auto surfaceIndex = surfaceCaches.size() - 1;
  auto emptyCount = countX * countY - requestCount;
  emptyTiles.reserve(emptyTiles.size() + static_cast<size_t>(emptyCount));
  std::vector<std::shared_ptr<Tile>> renderTiles = {};
  renderTiles.reserve(static_cast<size_t>(requestCount));
  for (int y = 0; y < countY; ++y) {
    for (int x = 0; x < countX; ++x) {
      auto tile = std::make_shared<Tile>();
      tile->sourceIndex = surfaceIndex;
      tile->sourceX = x;
      tile->sourceY = y;
      if (x < requestCountX && y < requestCountY) {
        renderTiles.push_back(std::move(tile));
      } else {
        emptyTiles.push_back(std::move(tile));
      }
    }
  }
  return renderTiles;
}

bool DisplayList::createEmptyTiles(const Surface* renderSurface) {
  DEBUG_ASSERT(renderSurface != nullptr);
  auto context = renderSurface->getContext();
  auto tileCount = nextSurfaceTileCount(context);
  if (tileCount <= 0) {
    return false;
  }
  int countX = 0;
  int countY = 0;
  GetAtlasTileGrid(tileCount, &countX, &countY);
  auto surface =
      Surface::Make(context, countX * _tileSize, countY * _tileSize, ColorType::RGBA_8888, 1, false,
                    renderSurface->renderFlags(), renderSurface->colorSpace());
  if (surface == nullptr) {
    return false;
  }
  surfaceCaches.push_back(std::move(surface));
  auto surfaceIndex = surfaceCaches.size() - 1;
  emptyTiles.reserve(emptyTiles.size() + static_cast<size_t>(countX * countY));
  for (int y = 0; y < countY; ++y) {
    for (int x = 0; x < countX; ++x) {
      auto tile = std::make_shared<Tile>();
      tile->sourceIndex = surfaceIndex;
      tile->sourceX = x;
      tile->sourceY = y;
      emptyTiles.push_back(std::move(tile));
    }
  }
  return !emptyTiles.empty();
}

int DisplayList::nextSurfaceTileCount(Context* context) const {
  DEBUG_ASSERT(context != nullptr);
  int surfaceTileCount = 0;
  for (auto& surface : surfaceCaches) {
    auto tileCountX = surface->width() / _tileSize;
    auto tileCountY = surface->height() / _tileSize;
    surfaceTileCount += tileCountX * tileCountY;
  }
  if (surfaceTileCount >= totalTileCount) {
    return 0;
  }
  auto maxTileCountPerAtlas = getMaxTileCountPerAtlas(context);
  return std::min(totalTileCount - surfaceTileCount, maxTileCountPerAtlas);
}

int DisplayList::getMaxTileCountPerAtlas(Context* context) const {
  auto maxTextureSize = std::min(context->gpu()->limits()->maxTextureDimension2D, MAX_ATLAS_SIZE);
  return (maxTextureSize / _tileSize) * (maxTextureSize / _tileSize);
}

// Fills the matrix and clip rect a task's tile is drawn with, and returns its raster scale.
static float GetTileDrawGeometry(const DrawTask& task, Matrix* viewMatrix, Rect* clipRect) {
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

bool DisplayList::drawTileTask(const DrawTask& task, CrossPassCache* crossPassCache,
                               RenderBudget* renderBudget, bool* borrowedCache) const {
  auto surface = surfaceCaches[task.sourceIndex()].get();
  DEBUG_ASSERT(surface != nullptr);
  auto canvas = surface->getCanvas();
  AutoCanvasRestore autoRestore(canvas);
  Matrix viewMatrix = Matrix::I();
  Rect clipRect = {};
  GetTileDrawGeometry(task, &viewMatrix, &clipRect);
  return drawRootLayer(surface, clipRect, viewMatrix, true, crossPassCache, true, renderBudget,
                       borrowedCache);
}

void DisplayList::drawScreenTasks(std::vector<DrawTask> screenTasks, std::vector<Rect> skippedRects,
                                  Surface* surface, bool autoClear) const {
  // Sort tasks by surface index to ensure they are drawn in batches.
  std::sort(screenTasks.begin(), screenTasks.end(), CompareDrawTaskSourceIndex);
  auto canvas = surface->getCanvas();
  AutoCanvasRestore autoRestore(canvas);
  Paint paint = {};
  paint.setAntiAlias(false);
  if (autoClear) {
    paint.setBlendMode(BlendMode::Src);
  }
  static SamplingOptions nearestSampling(FilterMode::Nearest, MipmapMode::None);
  static SamplingOptions linearSampling(FilterMode::Linear, MipmapMode::None);
  canvas->setMatrix(Matrix::MakeTrans(_contentOffset.x, _contentOffset.y));
  Rect tileRect = {};
  for (auto& task : screenTasks) {
    auto surfaceCache = surfaceCaches[task.sourceIndex()];
    DEBUG_ASSERT(surfaceCache != nullptr);
    for (auto& tile : task.getTiles()) {
      if (!tile->rasterized) {
        LOGE(
            "DisplayList::drawScreenTasks() Tile (%d, %d) at scale %g of atlas %zu was never "
            "rasterized.",
            tile->tileX, tile->tileY, task.rasterScale(), tile->sourceIndex);
        DEBUG_ASSERT(false);
      }
    }
    auto image = surfaceCache->makeImageSnapshot();
    if (image == nullptr) {
      LOGE(
          "DisplayList::drawScreenTasks() Atlas %zu has no snapshot, so the tile at (%d, %d) is "
          "left unpainted.",
          task.sourceIndex(), task.getTiles().front()->tileX, task.getTiles().front()->tileY);
    }
    auto& sampling = task.identityScale() ? nearestSampling : linearSampling;
    canvas->drawImageRect(image, task.sourceRect(), task.tileRect(), sampling, &paint,
                          SrcRectConstraint::Strict, &task.strictRect());
    tileRect.join(task.tileRect());
  }

  auto screenRect = Rect::MakeWH(surface->width(), surface->height());
  screenRect.offset(-_contentOffset.x, -_contentOffset.y);

  paint.setColor(_backgroundColor);
  for (auto& rect : skippedRects) {
    canvas->drawRect(rect, paint);
    tileRect.join(rect);
  }

  if (tileRect.contains(screenRect)) {
    return;
  }

  const auto currentZoomScale = ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision);
  auto renderBounds = _root->renderBounds;
  renderBounds.scale(currentZoomScale, currentZoomScale);
  renderBounds.roundOut();
  // Clip to render bounds because fallback tiles may extend beyond content due to roundOut.
  tileRect.intersect(renderBounds);

  paint.setColor(_backgroundColor);
  auto backgroundRect = GetNonIntersectingRects(screenRect, tileRect);
  for (auto& rect : backgroundRect) {
    canvas->drawRect(rect, paint);
  }
}

void DisplayList::renderDirtyRegions(Canvas* canvas, std::vector<Rect> dirtyRegions) {
  if (lastDirtyRegions.empty()) {
    for (size_t i = 0; i < MAX_DIRTY_REGION_FRAMES; ++i) {
      lastDirtyRegions.emplace_back();
    }
  }
  lastDirtyRegions.push_back(std::move(dirtyRegions));
  lastDirtyRegions.pop_front();
  Paint dirtyPaint = {};
  dirtyPaint.setAntiAlias(false);
  dirtyPaint.setColor(Color::Red());
  dirtyPaint.setAlpha(0.15f);
  AutoCanvasRestore autoRestore(canvas);
  canvas->resetMatrix();
  for (auto& regions : lastDirtyRegions) {
    for (auto& region : regions) {
      canvas->drawRect(region, dirtyPaint);
    }
  }
}

Matrix DisplayList::getViewMatrix() const {
  auto viewMatrix = Matrix::MakeScale(ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision));
  viewMatrix.postTranslate(_contentOffset.x, _contentOffset.y);
  return viewMatrix;
}

void DisplayList::resetCaches() {
  tilePool->clear();
  blankTiles->clear();
  surfaceCaches = {};
  totalTileCount = 0;
  emptyTiles.clear();
  pendingExactRedraws.clear();
  baseCostUs.clear();
  budgetStarveFrames = 0;
  hasZoomBlurTiles = false;
}

bool DisplayList::drawRootLayer(Surface* surface, const Rect& drawRect, const Matrix& viewMatrix,
                                bool autoClear, CrossPassCache* crossPassCache,
                                bool storeStyleSources, RenderBudget* renderBudget,
                                bool* borrowedCache) const {
  DEBUG_ASSERT(surface != nullptr);
  auto canvas = surface->getCanvas();
  auto context = surface->getContext();
  AutoCanvasRestore autoRestore(canvas);
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  bool fullScreen = drawRect == surfaceRect;
  if (!fullScreen) {
    canvas->clipRect(drawRect, false);
  }
  if (autoClear) {
    canvas->clear();
  }
  canvas->setMatrix(viewMatrix);
  DrawArgs args(context);
  DEBUG_ASSERT(viewMatrix.invertible());
  Matrix inverse = Matrix::I();
  viewMatrix.invert(&inverse);
  auto renderRect = MapZoomRectToWorld(drawRect, inverse);
  std::vector<Rect> renderRectsVec = {renderRect};
  args.renderRects = &renderRectsVec;
  args.dstColorSpace = surface->colorSpace();
  args.subtreeCacheMaxSize = _subtreeCacheMaxSize;
  args.renderBudget = renderBudget;
  args.borrowedCache = borrowedCache;
  // Draw background color before the layer tree. This ensures backgroundColor is only rendered
  // through the DisplayList::render() path, not when calling Layer::draw() directly.
  canvas->drawColor(_backgroundColor, BlendMode::SrcOver);
  // Consume pass: replay snapshots produced by the capture pass. When there is no capture for
  // this scale, snapshots is null and we fall back to NoOp, which makes background-sourced styles
  // silently no-op — matching the contour / 3D subtree semantics.
  // SrcOver compositing of the shared style output matches the style's own Src draw only over
  // an opaque backdrop, and caching only pays off when the frame renders through multiple
  // passes, so sharing is gated on both.
  auto* capture = crossPassCache != nullptr
                      ? crossPassCache->captureForScale(viewMatrix.getMaxScale())
                      : nullptr;
  BackgroundSnapshotMap* snapshots = nullptr;
  if (capture != nullptr) {
    snapshots = capture->snapshots.get();
    args.fragmentSequences = &capture->fragmentSequences;
  }
  // A cache can exist for another raster scale while this scale has no capture. Treat that case as
  // a surface path with no snapshots so styles are skipped rather than synthesized.
  BackgroundConsumer consumer(snapshots, snapshots != nullptr && _backgroundColor.isOpaque() &&
                                             snapshots->multiPass && snapshots->styleShareCompact);
  consumer.setPassScale(viewMatrix.getMaxScale());
  if (storeStyleSources) {
    consumer.setStoreStyleSources(true);
  }
  args.backgroundHandler = snapshots != nullptr ? &consumer : BackgroundHandler::NoOp();
  // The clear and the background color above must not count as content.
  auto drawingManager = context->drawingManager();
  auto drawMark = drawingManager->drawMark();
  _root->drawLayer(args, surface->getCanvas(), 1.0f, BlendMode::SrcOver);
  return drawingManager->hasDrawnSince(drawMark);
}

// Merges the rects that overlap or touch, so many styles sitting next to each other do not multiply
// the per-layer cull loop. Every join restarts the scan and a scan is O(n^2), so the loop is O(n^3)
// in the worst case: the callers size the list before calling.
void DisplayList::mergeCullRects(std::vector<Rect>* rects) {
  bool merged = true;
  while (merged) {
    merged = false;
    for (size_t i = 0; i < rects->size() && !merged; ++i) {
      for (size_t j = i + 1; j < rects->size(); ++j) {
        auto& current = (*rects)[i];
        const auto& other = (*rects)[j];
        auto joined = current;
        joined.join(other);
        // Merge when the bounding rect is no larger than the two areas combined: always true for a
        // shared edge or containment, and for overlaps that are nearly aligned, while a real gap is
        // left alone. The bounding rect may add a little area, which only draws a little more.
        auto joinedArea = joined.width() * joined.height();
        if (joinedArea <= current.width() * current.height() + other.width() * other.height()) {
          current = joined;
          rects->erase(rects->begin() + static_cast<long>(j));
          merged = true;
          break;
        }
      }
    }
  }
}

// Builds the list a capture culls its draw against. Merging only pays for a small list, and when
// too many groups stay apart, bounding them per captured rect keeps every rect inside its captured
// rect and still drops the rects no style reaches. Only when even that exceeds the budget, or
// covers more than the union does, the union is used, which may also span the gaps between captured
// rects. A union that spans those gaps wider than the captured rects themselves is not worth it:
// the capture then draws everything it would have drawn anyway, so the list is left empty and the
// caller keeps the captured rects.
std::vector<Rect> DisplayList::buildCullRects(const std::vector<Rect>& footprints,
                                              const std::vector<Rect>& captureRects) {
  auto narrowed = narrowCullRects(footprints, captureRects);
  if (narrowed.empty()) {
    return {};
  }
  if (narrowed.size() <= 4 * MAX_CULL_RECTS) {
    mergeCullRects(&narrowed);
    if (narrowed.size() <= MAX_CULL_RECTS) {
      return narrowed;
    }
  }
  auto unionRect = Rect::MakeEmpty();
  for (const auto& rect : narrowed) {
    unionRect.join(rect);
  }
  auto captureArea = 0.0f;
  for (const auto& rect : captureRects) {
    captureArea += rect.width() * rect.height();
  }
  auto unionArea = unionRect.width() * unionRect.height();
  auto perCapture = std::vector<Rect>{};
  perCapture.reserve(captureRects.size());
  for (const auto& captureRect : captureRects) {
    auto bounds = Rect::MakeEmpty();
    // Captured rects overlap once they are widened by the blur reach, so a piece narrowed to a
    // neighbour may reach into this one. Clipping it first keeps the bounds inside this rect, and
    // the neighbour still covers the piece in full.
    for (const auto& rect : narrowed) {
      auto clipped = rect;
      if (clipped.intersect(captureRect)) {
        bounds.join(clipped);
      }
    }
    if (!bounds.isEmpty()) {
      perCapture.push_back(bounds);
    }
  }
  // A frame that repaints more captured rects than the per-layer loop can afford has no list to
  // give: bounding them per rect would already exceed the budget, so it falls back to the union.
  if (perCapture.size() > MAX_CULL_RECTS) {
    return unionArea > captureArea ? std::vector<Rect>{} : std::vector<Rect>{unionRect};
  }
  auto perCaptureArea = 0.0f;
  for (const auto& rect : perCapture) {
    perCaptureArea += rect.width() * rect.height();
  }
  if (perCaptureArea <= unionArea) {
    return perCapture;
  }
  return unionArea > captureArea ? std::vector<Rect>{} : std::vector<Rect>{unionRect};
}

// A style reads the captured background under the recording it resolves, and only where it shows:
// within the blur reach of its visible region, which is what the footprint covers. The recording
// measures the same geometry the layer bounds do, but it is rounded out to the layer's own pixels,
// which are no larger than the captured ones since both follow the capture canvas scale, and the
// copy is then rounded out to the captured pixels. Widening a footprint by one captured pixel and
// rounding it out to that grid covers both roundings. A rotated layer reads no farther: the style
// resamples the copy on its own grid inside its content bounds.
static Rect RoundOutToCapturedPixels(const Rect& footprint, const Matrix& worldToPixel,
                                     const Matrix& pixelToWorld) {
  auto pixelRect = worldToPixel.mapRect(footprint);
  pixelRect.outset(1.0f, 1.0f);
  pixelRect.roundOut();
  return pixelToWorld.mapRect(pixelRect);
}

// Returns the world rects the capture may cull its draw to, or an empty list when the whole
// captured area has to be drawn. `worldRects` are the captured rects, already widened by the blur
// reach, and `pixelToWorld` maps a pixel of the captured background to the world.
std::vector<Rect> DisplayList::computeCaptureCullRects(const std::vector<Rect>& worldRects,
                                                       const Matrix& pixelToWorld) const {
  if (!captureCullingEnabledForTests) {
    return {};
  }
  Matrix worldToPixel = Matrix::I();
  if (!pixelToWorld.invert(&worldToPixel)) {
    return {};
  }
  auto captureBounds = Rect::MakeEmpty();
  for (const auto& rect : worldRects) {
    captureBounds.join(rect);
  }
  // An empty list means no style samples inside this capture, so there is nothing to narrow the
  // draw to, but the capture still runs: keeping the whole area only costs the culling for this
  // frame.
  auto footprints = collectBackgroundFootprints(captureBounds);
  if (footprints.empty()) {
    return {};
  }
  for (auto& footprint : footprints) {
    footprint = RoundOutToCapturedPixels(footprint, worldToPixel, pixelToWorld);
  }
  return buildCullRects(footprints, worldRects);
}

// Intersects each footprint with each captured rect instead of with their union, so the narrowed
// cull never covers more than the capture would have drawn without the footprints. Footprints that
// overlap no captured rect are dropped.
std::vector<Rect> DisplayList::narrowCullRects(const std::vector<Rect>& footprints,
                                               const std::vector<Rect>& captureRects) {
  std::vector<Rect> narrowed = {};
  narrowed.reserve(footprints.size());
  for (const auto& footprint : footprints) {
    for (const auto& captureRect : captureRects) {
      auto clipped = footprint;
      if (clipped.intersect(captureRect)) {
        narrowed.push_back(clipped);
      }
    }
  }
  return narrowed;
}

// Walks only the subtrees that hold a background style. A style blurs the backdrop of its whole
// content, which its render bounds cover, so the footprint of a layer nothing cuts also covers
// every style below it until a scrollRect or a mask cuts that subtree again. A cut layer still
// blurs the backdrop of its whole content, so a pixel next to the cut reads up to the blur reach
// beyond it, and widening the footprint by that reach covers every style below it for good.
// `clipped` tells whether this layer or an ancestor is cut, and `covered` whether a footprint above
// already covers this layer.
//
// The culling is right only while a style reads no backdrop outside its footprint: the recording it
// resolves has to stay inside the layer bounds up to its pixel rounding, and a cut layer may read
// the reach beyond those bounds, which is why it is widened here. A shape measured wider than it
// draws would break that, so the stroke measurement of rects, round rects and ovals stopped adding
// a miter those shapes cannot reach.
bool DisplayList::HasVisibleOwnBackgroundStyle(const Layer* layer, float alpha, float scale) {
  if (layer == nullptr || !layer->hasOwnBackgroundStyle(alpha)) {
    return false;
  }
  for (const auto& style : layer->_layerStyles) {
    if (style == nullptr || (style->extraSourceType() &
                             static_cast<uint32_t>(LayerStyleExtraSourceType::Background)) == 0) {
      continue;
    }
    if (!BackgroundHandler::IsNegligibleBackgroundStyle(style.get(), scale)) {
      return true;
    }
  }
  return false;
}

void DisplayList::collectBackgroundFootprintEntries(const Layer* layer, const Rect& bounds,
                                                    bool clipped, bool covered,
                                                    std::vector<BackgroundFootprint>* entries,
                                                    float alpha, float scale) {
  if (layer->maxBackgroundOutset <= 0 || !layer->bitFields.visible || layer->_alpha <= 0 ||
      !Rect::Intersects(bounds, layer->renderBounds)) {
    return;
  }
  if (layer->_scrollRect != nullptr || layer->hasValidMask()) {
    clipped = true;
    covered = false;
  }
  if (!covered && layer->hasOwnBackgroundStyle(alpha)) {
    auto footprint = layer->renderBounds;
    if (clipped) {
      footprint.outset(layer->maxBackgroundOutset, layer->maxBackgroundOutset);
    }
    entries->push_back({footprint, layer, alpha, scale});
    if (clipped) {
      return;
    }
    covered = true;
  }
  for (const auto& child : layer->_children) {
    auto childScale = scale * child->getMatrixWithScrollRect().asMatrix().getMaxScale();
    collectBackgroundFootprintEntries(child.get(), bounds, clipped, covered, entries,
                                      alpha * child->_alpha, childScale);
  }
}

std::vector<DisplayList::BackgroundFootprint> DisplayList::collectFrameFootprints(
    const std::vector<DrawTask>& tileTasks) const {
  auto worldBounds = Rect::MakeEmpty();
  for (const auto& task : tileTasks) {
    auto rasterScale = task.rasterScale();
    if (FloatNearlyZero(rasterScale)) {
      continue;
    }
    auto viewMatrix = Matrix::MakeScale(rasterScale);
    Matrix inverse = Matrix::I();
    if (!viewMatrix.invert(&inverse)) {
      continue;
    }
    worldBounds.join(MapZoomRectToWorld(task.tileRect(), inverse));
  }
  if (worldBounds.isEmpty()) {
    return {};
  }
  worldBounds.outset(_root->maxBackgroundOutset, _root->maxBackgroundOutset);
  std::vector<BackgroundFootprint> entries = {};
  collectBackgroundFootprintEntries(_root.get(), worldBounds, false, false, &entries, 1.0f, 1.0f);
  return entries;
}

void DisplayList::collectBackgroundFootprints(const Layer* layer, const Rect& bounds, bool clipped,
                                              bool covered, std::vector<Rect>* footprints,
                                              float alpha) {
  if (layer->maxBackgroundOutset <= 0 || !layer->bitFields.visible || layer->_alpha <= 0 ||
      !Rect::Intersects(bounds, layer->renderBounds)) {
    return;
  }
  if (layer->_scrollRect != nullptr || layer->hasValidMask()) {
    clipped = true;
    covered = false;
  }
  if (!covered && layer->hasOwnBackgroundStyle(alpha)) {
    auto footprint = layer->renderBounds;
    if (clipped) {
      footprint.outset(layer->maxBackgroundOutset, layer->maxBackgroundOutset);
    }
    footprints->push_back(footprint);
    if (clipped) {
      return;
    }
    covered = true;
  }
  for (const auto& child : layer->_children) {
    collectBackgroundFootprints(child.get(), bounds, clipped, covered, footprints,
                                alpha * child->_alpha);
  }
}

std::vector<Rect> DisplayList::collectBackgroundFootprints(const Rect& worldBounds) const {
  std::vector<Rect> footprints = {};
  collectBackgroundFootprints(_root.get(), worldBounds, false, false, &footprints, 1.0f);
  return footprints;
}

bool DisplayList::HasVisibleBackgroundStyle(const Layer* layer, const Rect& unionRect,
                                            const std::vector<Rect>& rects, float scale) {
  if (layer->maxBackgroundOutset <= 0 || !Rect::Intersects(unionRect, layer->renderBounds)) {
    return false;
  }
  // The root is drawn without its own visibility, alpha or matrix, so only its children apply them.
  auto isRoot = layer->_parent == nullptr;
  if (!isRoot && (!layer->bitFields.visible || layer->_alpha <= 0)) {
    return false;
  }
  auto layerScale =
      isRoot ? scale : scale * layer->getMatrixWithScrollRect().asMatrix().getMaxScale();
  for (const auto& style : layer->_layerStyles) {
    if (style == nullptr || (style->extraSourceType() &
                             static_cast<uint32_t>(LayerStyleExtraSourceType::Background)) == 0) {
      continue;
    }
    // The draw path leaves such a style out entirely, so nothing would read its snapshot.
    if (BackgroundHandler::IsNegligibleBackgroundStyle(style.get(), layerScale)) {
      continue;
    }
    // The union covers the gaps between scattered rects; the capture culls against each rect, so
    // a layer that only touches a gap would produce nothing.
    for (const auto& rect : rects) {
      if (Rect::Intersects(rect, layer->renderBounds)) {
        return true;
      }
    }
    return false;
  }
  for (const auto& child : layer->_children) {
    if (HasVisibleBackgroundStyle(child.get(), unionRect, rects, layerScale)) {
      return true;
    }
  }
  return false;
}

std::vector<Rect> DisplayList::makeStyleSourceRects(const std::vector<Rect>& renderRects,
                                                    const Matrix& viewMatrix) const {
  std::vector<Rect> worldRects = {};
  if (!MapRenderRectsToWorld(renderRects, viewMatrix, &worldRects)) {
    return {};
  }
  for (auto& worldRect : worldRects) {
    worldRect.outset(_root->maxBackgroundOutset, _root->maxBackgroundOutset);
  }
  return worldRects;
}

std::unique_ptr<CrossPassCache> DisplayList::captureBackgrounds(
    Surface* surface, const std::vector<Rect>& renderRects, const Matrix& viewMatrix) const {
  auto crossPassCache = std::make_unique<CrossPassCache>();
  if (captureBackgroundsInto(surface, renderRects, viewMatrix, crossPassCache.get()) !=
      BackgroundCaptureStatus::Captured) {
    return nullptr;
  }
  return crossPassCache;
}

DisplayList::BackgroundCaptureStatus DisplayList::captureBackgroundsInto(
    Surface* surface, const std::vector<Rect>& renderRects, const Matrix& viewMatrix,
    CrossPassCache* cache) const {
  DEBUG_ASSERT(surface != nullptr);
  DEBUG_ASSERT(cache != nullptr);
  if (!_root->hasBackgroundStyle(1.0f)) {
    return BackgroundCaptureStatus::Empty;
  }
  if (renderRects.empty()) {
    return BackgroundCaptureStatus::Empty;
  }
  auto context = surface->getContext();
  if (context == nullptr) {
    return BackgroundCaptureStatus::Failed;
  }
  // createBackgroundSource takes a surface-pixel-space rect for sizing; BackgroundCapturer::Run
  // takes world-space renderRects (pre-outset by blur sampling range) for per-rect culling.
  Rect surfaceUnion = Rect::MakeEmpty();
  std::vector<Rect> worldRects = {};
  if (!MapRenderRectsToWorld(renderRects, viewMatrix, &worldRects, &surfaceUnion)) {
    return BackgroundCaptureStatus::Failed;
  }
  if (worldRects.empty()) {
    return BackgroundCaptureStatus::Empty;
  }
  auto visibleRects = worldRects;
  // A background style whose blur radius is under a pixel on the device cannot change the picture:
  // it is the same rule the draw path uses to skip such a style. When every style in range is like
  // that, the capture would draw the tree and produce nothing, so skip it, because a capture that
  // produces no snapshot is pure cost.
  auto deviceScale = viewMatrix.getMaxScale();
  // Quick reject: renderBounds covers the subtree, so one test against the union of the rects
  // settles whether any layer inside can contribute at all.
  Rect unionRect = Rect::MakeEmpty();
  for (const auto& rect : worldRects) {
    unionRect.join(rect);
  }
  if (!HasVisibleBackgroundStyle(_root.get(), unionRect, worldRects, deviceScale)) {
    return BackgroundCaptureStatus::Empty;
  }
  // Expand by the max blur outset so layers whose bounds sit just outside the dirty rects but
  // still contribute pixels to the blur sampling region are not culled by the capture pass.
  for (auto& rect : worldRects) {
    rect.outset(_root->maxBackgroundOutset, _root->maxBackgroundOutset);
  }
  CrossPassCache::ScaleCapture capture = {};
  capture.rasterScale = viewMatrix.getMaxScale();
  DrawArgs args(context);
  args.dstColorSpace = surface->colorSpace();
  args.subtreeCacheMaxSize = _subtreeCacheMaxSize;
  args.fragmentSequences = &capture.fragmentSequences;
  auto bgSource =
      _root->createBackgroundSource(context, surfaceUnion, viewMatrix, false, args.dstColorSpace);
  if (bgSource == nullptr) {
    return BackgroundCaptureStatus::Failed;
  }
  // The layers to draw can be narrowed to the area the background styles sample, while the surface
  // still covers every render rect: keeping the captured area unchanged keeps the multi-pass
  // structure (and the style output sharing that depends on it) intact.
  auto culledRects = computeCaptureCullRects(worldRects, bgSource->backgroundMatrix());
  auto cullWorldRects = worldRects;
  if (!culledRects.empty()) {
    cullWorldRects = std::move(culledRects);
  }
  auto snapshotMap = std::make_unique<BackgroundSnapshotMap>();
  snapshotMap->multiPass = renderRects.size() > 1;
  snapshotMap->visibleRects = std::move(visibleRects);
  snapshotMap->renderTargetWidth = surface->width();
  snapshotMap->renderTargetHeight = surface->height();
  {
    auto unionRect = Rect::MakeEmpty();
    for (const auto& rect : renderRects) {
      unionRect.join(rect);
    }
    auto sumArea = 0.0;
    for (const auto& rect : renderRects) {
      sumArea += static_cast<double>(rect.width()) * static_cast<double>(rect.height());
    }
    constexpr double MaxUnionOverSum = 2.0;
    snapshotMap->styleShareCompact =
        sumArea <= 0.0 ||
        static_cast<double>(unionRect.width()) * static_cast<double>(unionRect.height()) <=
            MaxUnionOverSum * sumArea;
  }
  // Draw backgroundColor before the layer tree so that the capture pass includes it as part of
  // the background for blur/backdrop effects.
  if (_backgroundColor != Color::Transparent()) {
    bgSource->getCanvas()->drawColor(_backgroundColor, BlendMode::SrcOver);
  }
  // The cached layer style sources are reused by every pass drawing with this map.
  snapshotMap->styleSourceRects = worldRects;
  snapshotMap->styleSourceScale = capture.rasterScale;
  BackgroundCapturer::Run(_root.get(), args, std::move(bgSource), snapshotMap.get(), cullWorldRects,
                          snapshotMap->styleSourceRects, 1.0f);
  capture.snapshots = std::move(snapshotMap);
  cache->appendCapture(std::move(capture));
  return BackgroundCaptureStatus::Captured;
}

void DisplayList::updateMousePosition() {
  if (lastZoomScaleInt == _zoomScaleInt) {
    mousePosition += (lastContentOffset - _contentOffset);
    return;
  }

  const auto scale = ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision) /
                     ToZoomScaleFloat(lastZoomScaleInt, _zoomScalePrecision);
  DEBUG_ASSERT(scale != 1.0f);
  const auto invScaleFactor = 1.0f / (1.0f - scale);
  mousePosition = (_contentOffset - lastContentOffset * scale) * invScaleFactor;
  mousePosition -= _contentOffset;
}

}  // namespace tgfx
