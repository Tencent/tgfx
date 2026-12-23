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

#include "layers/displaylist/render/tile/TileFallbackTree.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/render/tile/DrawTask.h"

namespace tgfx {
static TreeLevelCoverage* FindFinestCoverage(std::vector<TreeLevelCoverage>* coverages,
                                             const Rect& zoomRect, float zoomScale, int tileSize);

// The size of the sub-tiles a tile is split into when it is filled from tiles of another scale.
static constexpr int FALLBACK_SUB_TILE_SIZE = 64;
// Refine candidates pack the coverage index in the high bits and the tile index in the low bits;
// coverage count is bounded by MAX_TREE_LEVEL_COUNT, so 16 bits are enough for the coverage index.
static constexpr int REFINE_INDEX_BITS = 48;
// How many of the scales the pool holds are tried when a cell is filled from another scale. The
// closest ones are the sharpest, and every further scale multiplies the pool lookups.
static constexpr size_t MAX_FALLBACK_SCALES = 4;

struct SubTileLayout {
  float originX = 0.0f;
  float originY = 0.0f;
  int count = 1;
  float size = 0.0f;
  Rect tileRect = {};
  Rect renderRect = {};

  SubTileLayout(int tileX, int tileY, int tileSize, const Rect& clipRect) {
    originX = static_cast<float>(tileX) * static_cast<float>(tileSize);
    originY = static_cast<float>(tileY) * static_cast<float>(tileSize);
    count = std::max(tileSize / FALLBACK_SUB_TILE_SIZE, 1);
    size = static_cast<float>(tileSize) / static_cast<float>(count);
    tileRect = Rect::MakeXYWH(originX, originY, static_cast<float>(tileSize),
                              static_cast<float>(tileSize));
    if (!tileRect.intersect(clipRect)) {
      tileRect.setEmpty();
    }
    renderRect = clipRect;
  }

  Rect subTileRect(int subTileX, int subTileY) const {
    return Rect::MakeXYWH(originX + static_cast<float>(subTileX) * size,
                          originY + static_cast<float>(subTileY) * size, size, size);
  }
};

// Computes the raster grid tiles a zoom grid rect covers. Each edge multiplies by rasterScale
// before dividing by zoomScale in double precision so large zoom grid coordinates keep exact
// integer boundaries.
static TileRange GetScaledTileRange(const Rect& zoomRect, float zoomScale, float rasterScale,
                                    int tileSize) {
  const auto tileSizeDouble = static_cast<double>(tileSize);
  const auto rasterScaleDouble = static_cast<double>(rasterScale);
  const auto zoomScaleDouble = static_cast<double>(zoomScale);
  const auto rasterLeft = static_cast<double>(zoomRect.left) * rasterScaleDouble / zoomScaleDouble;
  const auto rasterTop = static_cast<double>(zoomRect.top) * rasterScaleDouble / zoomScaleDouble;
  const auto rasterRight =
      static_cast<double>(zoomRect.right) * rasterScaleDouble / zoomScaleDouble;
  const auto rasterBottom =
      static_cast<double>(zoomRect.bottom) * rasterScaleDouble / zoomScaleDouble;
  constexpr auto minValue = static_cast<double>(std::numeric_limits<int>::min());
  constexpr auto maxValue = static_cast<double>(std::numeric_limits<int>::max());
  const auto startX = std::floor(std::clamp(rasterLeft / tileSizeDouble, minValue, maxValue));
  const auto startY = std::floor(std::clamp(rasterTop / tileSizeDouble, minValue, maxValue));
  const auto endX = std::ceil(std::clamp(rasterRight / tileSizeDouble, minValue, maxValue));
  const auto endY = std::ceil(std::clamp(rasterBottom / tileSizeDouble, minValue, maxValue));
  return {static_cast<int>(startX), static_cast<int>(startY),
          static_cast<int>(std::clamp(endX - startX, minValue, maxValue)),
          static_cast<int>(std::clamp(endY - startY, minValue, maxValue))};
}

struct AxisMapping {
  double sourceStart = 0.0;
  double sourceEnd = 0.0;
  double destStart = 0.0;
  double destEnd = 0.0;
};

struct AxisMappingContext {
  double tileSize = 0.0;
  double zoomScale = 0.0;
  double rasterScale = 0.0;
  double rasterToZoom = 0.0;
};

static bool MapFallbackAxis(int tileIndex, int sourceIndex, const AxisMappingContext& context,
                            double clipStart, double clipEnd, double viewportOrigin,
                            AxisMapping* result) {
  const auto tileStart =
      static_cast<double>(tileIndex) * context.tileSize * context.zoomScale / context.rasterScale;
  const auto tileEnd = static_cast<double>(tileIndex + 1) * context.tileSize * context.zoomScale /
                       context.rasterScale;
  const auto clippedStart = std::max(tileStart, clipStart);
  const auto clippedEnd = std::min(tileEnd, clipEnd);
  if (!(clippedStart < clippedEnd)) {
    return false;
  }
  const auto sourceStart = static_cast<double>(sourceIndex) * context.tileSize +
                           (clippedStart - tileStart) / context.rasterToZoom;
  const auto sourceEnd = static_cast<double>(sourceIndex) * context.tileSize +
                         (clippedEnd - tileStart) / context.rasterToZoom;
  *result = {sourceStart, sourceEnd, clippedStart - viewportOrigin, clippedEnd - viewportOrigin};
  return true;
}

// Maps a fallback tile cell to its destination rect in viewport-local surface pixels and its source
// rect in the atlas. viewportOrigin is the viewport top-left in zoom grid space. The mapping and
// clipping keep double precision until the output rects are assembled, so the boundaries stay
// aligned and keep subpixel precision at high zoom scales.
static bool MapFallbackTileRects(int tileX, int tileY, int sourceX, int sourceY, int tileSize,
                                 float zoomScale, float rasterScale, const Rect& zoomRect,
                                 const Point& viewportOrigin, Rect* sourceRect, Rect* tileRect) {
  const auto tileSizeDouble = static_cast<double>(tileSize);
  const auto zoomScaleDouble = static_cast<double>(zoomScale);
  const auto rasterScaleDouble = static_cast<double>(rasterScale);
  const auto context = AxisMappingContext{tileSizeDouble, zoomScaleDouble, rasterScaleDouble,
                                          zoomScaleDouble / rasterScaleDouble};
  AxisMapping xAxis = {};
  AxisMapping yAxis = {};
  if (!MapFallbackAxis(tileX, sourceX, context, zoomRect.left, zoomRect.right, viewportOrigin.x,
                       &xAxis) ||
      !MapFallbackAxis(tileY, sourceY, context, zoomRect.top, zoomRect.bottom, viewportOrigin.y,
                       &yAxis)) {
    return false;
  }
  if (sourceRect != nullptr) {
    *sourceRect =
        Rect::MakeLTRB(static_cast<float>(xAxis.sourceStart), static_cast<float>(yAxis.sourceStart),
                       static_cast<float>(xAxis.sourceEnd), static_cast<float>(yAxis.sourceEnd));
  }
  *tileRect =
      Rect::MakeLTRB(static_cast<float>(xAxis.destStart), static_cast<float>(yAxis.destStart),
                     static_cast<float>(xAxis.destEnd), static_cast<float>(yAxis.destEnd));
  return true;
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
    coverage.range = GetScaledTileRange(renderRect, zoomScale, coverage.rasterScale, tileSize);
    auto cellCount = static_cast<size_t>(coverage.range.countX * coverage.range.countY);
    coverage.tiles.resize(cellCount);
    coverage.blanks.resize(cellCount, false);
    for (auto tileY = coverage.range.startY; tileY < coverage.range.endY(); ++tileY) {
      for (auto tileX = coverage.range.startX; tileX < coverage.range.endX(); ++tileX) {
        TileKey key = {tileX, tileY, coverage.rasterScale};
        auto tile = tilePool->find(key);
        if (tile != nullptr && !tile->ready) {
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

static std::vector<FallbackScale> CollectFallbackScales(
    const TilePool* tilePool, float zoomScale, const Rect& renderRect, int tileSize,
    const std::vector<TreeLevelCoverage>& coverages);

TileFallbackTree::TileFallbackTree(TileStorage* storage, float zoomScale, const Rect& renderRect,
                                   int levelCount, const Point& viewportOrigin)
    : storage(storage), tilePool(storage->pool()), zoomScale(zoomScale),
      tileSize(storage->options()->tileSize), renderRect(renderRect),
      viewportOrigin(viewportOrigin) {
  if (levelCount > 0) {
    coverages = CollectTreeCoverages(tilePool, storage->blankTileSet(), zoomScale, renderRect,
                                     tileSize, levelCount);
  }
}

void TileFallbackTree::ensureFallbackScales() {
  if (fallbackScalesReady) {
    return;
  }
  fallbackScales = CollectFallbackScales(tilePool, zoomScale, renderRect, tileSize, coverages);
  fallbackScalesReady = true;
}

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
// sub-tile only when one of them covers the whole sub-tile. At the same distance a scale finer than
// the current one comes first, so the sharper tile shows.
static std::vector<FallbackScale> CollectFallbackScales(
    const TilePool* tilePool, float zoomScale, const Rect& renderRect, int tileSize,
    const std::vector<TreeLevelCoverage>& coverages) {
  std::vector<FallbackScale> scales = {};
  std::unordered_map<float, TileRange> visibleRanges = {};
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
    if (tile == nullptr || !tile->ready) {
      continue;
    }
    auto rangeIndex = visibleRanges.find(key.rasterScale);
    if (rangeIndex == visibleRanges.end()) {
      auto range = GetScaledTileRange(renderRect, zoomScale, key.rasterScale, tileSize);
      rangeIndex = visibleRanges.emplace(key.rasterScale, range).first;
    }
    const auto& range = rangeIndex->second;
    if (key.tileX < range.startX || key.tileX >= range.endX() || key.tileY < range.startY ||
        key.tileY >= range.endY()) {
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
  const auto range = GetScaledTileRange(zoomRect, zoomScale, scale.rasterScale, tileSize);
  if (range.countX <= 0 || range.countY <= 0) {
    return false;
  }
  const auto tileCount = static_cast<double>(scale.tiles.size());
  if (static_cast<double>(range.countX) > tileCount ||
      static_cast<double>(range.countY) > tileCount ||
      static_cast<double>(range.countX) * static_cast<double>(range.countY) > tileCount) {
    return false;
  }
  for (auto tileY = range.startY; tileY < range.endY(); ++tileY) {
    for (auto tileX = range.startX; tileX < range.endX(); ++tileX) {
      if (scale.tiles.find({tileX, tileY, scale.rasterScale}) == scale.tiles.end()) {
        return false;
      }
    }
  }
  if (rangeOut != nullptr) {
    *rangeOut = range;
  }
  return true;
}

static bool ScaleRangeAvailable(const FallbackScale& scale, const TilePool* tilePool,
                                const TileRange& range) {
  for (auto tileY = range.startY; tileY < range.endY(); ++tileY) {
    for (auto tileX = range.startX; tileX < range.endX(); ++tileX) {
      auto tile = tilePool->find({tileX, tileY, scale.rasterScale});
      if (tile == nullptr || !tile->ready) {
        return false;
      }
    }
  }
  return true;
}

// Returns the first fallback scale whose drawn tiles fully cover the sub-tile and are still held
// drawn by the pool, together with the covered tile range.
static const FallbackScale* FindCoveringFallbackScale(const std::vector<FallbackScale>& scales,
                                                      const TilePool* tilePool, float zoomScale,
                                                      const Rect& subTileRect, int tileSize,
                                                      TileRange* rangeOut) {
  for (const auto& scale : scales) {
    TileRange range = {};
    if (ScaleFullyCoversRect(scale, zoomScale, subTileRect, tileSize, &range) &&
        ScaleRangeAvailable(scale, tilePool, range)) {
      if (rangeOut != nullptr) {
        *rangeOut = range;
      }
      return &scale;
    }
  }
  return nullptr;
}

// Draws one sub-tile of the zoom cells from the first fallback scale whose drawn tiles fully cover
// it. The sub-tile is owned by a single scale; when no scale covers it completely it is left to
// the background.
static bool AppendSubTileScaleTasks(const std::vector<FallbackScale>& scales, TilePool* tilePool,
                                    float zoomScale, const Rect& subTileRect, int tileSize,
                                    const Point& viewportOrigin, std::vector<DrawTask>* tasks) {
  TileRange range = {};
  auto* scale =
      FindCoveringFallbackScale(scales, tilePool, zoomScale, subTileRect, tileSize, &range);
  if (scale == nullptr) {
    return false;
  }
  for (auto tileY = range.startY; tileY < range.endY(); ++tileY) {
    for (auto tileX = range.startX; tileX < range.endX(); ++tileX) {
      TileKey key = {tileX, tileY, scale->rasterScale};
      auto tile = tilePool->find(key);
      Rect sourceRect = {};
      Rect tileRect = {};
      if (!MapFallbackTileRects(tile->tileX, tile->tileY, tile->sourceX, tile->sourceY, tileSize,
                                zoomScale, scale->rasterScale, subTileRect, viewportOrigin,
                                &sourceRect, &tileRect)) {
        continue;
      }
      tasks->emplace_back(tile, tileSize, sourceRect, tileRect, zoomScale == scale->rasterScale);
      tilePool->touch(key);
    }
  }
  return true;
}

// Blank cells go to backgroundRects, in viewport-local surface pixels.
static void AppendFallbackScreenTasks(TreeLevelCoverage* coverage, float zoomScale,
                                      const Point& viewportOrigin, const Rect& zoomRect,
                                      int tileSize, std::vector<DrawTask>* tasks,
                                      std::vector<Rect>* backgroundRects) {
  const auto range = GetScaledTileRange(zoomRect, zoomScale, coverage->rasterScale, tileSize);
  const auto startX = std::max(range.startX, coverage->range.startX);
  const auto startY = std::max(range.startY, coverage->range.startY);
  const auto endX = std::min(range.endX(), coverage->range.endX());
  const auto endY = std::min(range.endY(), coverage->range.endY());
  for (auto tileY = startY; tileY < endY; ++tileY) {
    for (auto tileX = startX; tileX < endX; ++tileX) {
      Rect tileRect = {};
      if (coverage->isBlank(tileX, tileY)) {
        if (!MapFallbackTileRects(tileX, tileY, 0, 0, tileSize, zoomScale, coverage->rasterScale,
                                  zoomRect, viewportOrigin, nullptr, &tileRect)) {
          continue;
        }
        backgroundRects->push_back(tileRect);
      } else {
        auto tile = coverage->tileAt(tileX, tileY);
        if (tile == nullptr) {
          continue;
        }
        Rect sourceRect = {};
        if (!MapFallbackTileRects(tile->tileX, tile->tileY, tile->sourceX, tile->sourceY, tileSize,
                                  zoomScale, coverage->rasterScale, zoomRect, viewportOrigin,
                                  &sourceRect, &tileRect)) {
          continue;
        }
        tasks->emplace_back(tile, tileSize, sourceRect, tileRect,
                            zoomScale == coverage->rasterScale);
      }
    }
  }
}

// Resolves one cell of the zoom cells from the collected coverages and fallback scales. With checkOnly
// set it only reports whether any visible part of the cell has nothing to draw, returning early on
// the first uncovered sub-tile. Otherwise it appends the tasks and background rects for the cell.
bool TileFallbackTree::resolveCellFallback(int tileX, int tileY, std::vector<DrawTask>* tasks,
                                           std::vector<Rect>* backgroundRects,
                                           CellResolveMode mode) {
  ensureFallbackScales();
  SubTileLayout subTiles(tileX, tileY, tileSize, renderRect);
  if (subTiles.tileRect.isEmpty()) {
    return false;
  }
  const auto& tileRect = subTiles.tileRect;
  if (coverages.empty()) {
    if (fallbackScales.empty()) {
      if (mode == CellResolveMode::Append) {
        backgroundRects->push_back(MapZoomRectToViewport(tileRect, viewportOrigin));
      }
      return true;
    }
    if (mode == CellResolveMode::Append &&
        AppendSubTileScaleTasks(fallbackScales, tilePool, zoomScale, tileRect, tileSize,
                                viewportOrigin, tasks)) {
      return false;
    }
  } else {
    auto coverage = FindFinestCoverage(&coverages, tileRect, zoomScale, tileSize);
    if (mode == CellResolveMode::Check) {
      if (coverage != nullptr) {
        return false;
      }
    } else if (coverage == &coverages.front()) {
      AppendFallbackScreenTasks(coverage, zoomScale, viewportOrigin, tileRect, tileSize, tasks,
                                backgroundRects);
      return false;
    }
  }
  for (int subTileY = 0; subTileY < subTiles.count; subTileY++) {
    for (int subTileX = 0; subTileX < subTiles.count; subTileX++) {
      auto subTileRect = subTiles.subTileRect(subTileX, subTileY);
      if (!subTileRect.intersect(subTiles.renderRect)) {
        continue;
      }
      if (auto coverage = FindFinestCoverage(&coverages, subTileRect, zoomScale, tileSize)) {
        if (mode == CellResolveMode::Append) {
          AppendFallbackScreenTasks(coverage, zoomScale, viewportOrigin, subTileRect, tileSize,
                                    tasks, backgroundRects);
        }
      } else if (mode == CellResolveMode::Check) {
        if (FindCoveringFallbackScale(fallbackScales, tilePool, zoomScale, subTileRect, tileSize,
                                      nullptr) == nullptr) {
          return true;
        }
      } else if (!AppendSubTileScaleTasks(fallbackScales, tilePool, zoomScale, subTileRect,
                                          tileSize, viewportOrigin, tasks)) {
        backgroundRects->push_back(MapZoomRectToViewport(subTileRect, viewportOrigin));
      }
    }
  }
  return false;
}

bool TileFallbackTree::hasUncoveredSubTile(const std::pair<int, int>& cell) {
  return resolveCellFallback(cell.first, cell.second, nullptr, nullptr, CellResolveMode::Check);
}

void TileFallbackTree::appendFallbackTasks(const std::pair<int, int>& cell,
                                           std::vector<DrawTask>* tasks,
                                           std::vector<Rect>* backgroundRects) {
  resolveCellFallback(cell.first, cell.second, tasks, backgroundRects, CellResolveMode::Append);
}

bool TileFallbackTree::CompareRefineCandidate(const RefineCandidate& a, const RefineCandidate& b) {
  return a.coverageIndex > b.coverageIndex;
}

// Returns the tiles of a level that are neither cached nor blank under any of the given zoomed
// rects, each listed once, in the raster cells of that level.
static std::vector<std::pair<int, int>> CollectMissingTreeTiles(const TreeLevelCoverage& coverage,
                                                                const std::vector<Rect>& zoomRects,
                                                                float zoomScale, int tileSize) {
  std::vector<std::pair<int, int>> cells = {};
  std::unordered_set<size_t> requested = {};
  for (auto& rect : zoomRects) {
    auto range = GetScaledTileRange(rect, zoomScale, coverage.rasterScale, tileSize);
    for (auto tileY = range.startY; tileY < range.endY(); ++tileY) {
      for (auto tileX = range.startX; tileX < range.endX(); ++tileX) {
        if (!coverage.isCovered(tileX, tileY) &&
            requested.insert(coverage.indexOf(tileX, tileY)).second) {
          cells.emplace_back(tileX, tileY);
        }
      }
    }
  }
  return cells;
}

static TreeLevelCoverage* FindFinestCoverage(std::vector<TreeLevelCoverage>* coverages,
                                             const Rect& zoomRect, float zoomScale, int tileSize) {
  for (auto& coverage : *coverages) {
    auto range = GetScaledTileRange(zoomRect, zoomScale, coverage.rasterScale, tileSize);
    bool covered = true;
    for (auto tileY = range.startY; tileY < range.endY() && covered; ++tileY) {
      for (auto tileX = range.startX; tileX < range.endX(); ++tileX) {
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

size_t TileFallbackTree::rasterizeTiles(const Surface* surface,
                                        const std::vector<std::pair<int, int>>& cells,
                                        TreeLevelCoverage* coverage,
                                        std::vector<DrawTask>* tileTasks, TreeTileKind kind) {
  const bool base = kind != TreeTileKind::Refined;
  const bool required = kind == TreeTileKind::BaseRequired;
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
    if (existing->scheduled) {
      // A task already owns this tile this frame, so rasterizing it again would only redraw it.
      continue;
    }
    existing->scheduled = true;
    DrawTask task(existing, tileSize, coverage->rasterScale);
    task.setTreeLevel(coverage->level);
    task.setBase(base);
    task.setOptional(!required);
    tileTasks->push_back(std::move(task));
    ++rasterized;
  }
  auto treeTiles = storage->getFreeTiles(surface, newCells.size());
  for (size_t i = 0; i < treeTiles.size(); ++i) {
    auto& tile = treeTiles[i];
    tile->tileX = newCells[i].first;
    tile->tileY = newCells[i].second;
    tilePool->insert({tile->tileX, tile->tileY, coverage->rasterScale}, tile);
    coverage->tileAt(tile->tileX, tile->tileY) = tile;
    tile->scheduled = true;
    DrawTask task(tile, tileSize, coverage->rasterScale);
    task.setTreeLevel(coverage->level);
    task.setBase(base);
    task.setOptional(!required);
    tileTasks->push_back(std::move(task));
  }
  return rasterized + treeTiles.size();
}

void TileFallbackTree::rasterizeFallbackTiles(const Surface* surface,
                                              const std::vector<std::pair<int, int>>& fallbackCells,
                                              bool viewportChanged, int* remainingRefinements,
                                              std::vector<DrawTask>* tileTasks) {
  if (fallbackCells.empty() || coverages.empty()) {
    return;
  }
  rasterizeUncoveredCells(surface, fallbackCells, remainingRefinements, tileTasks);
  if (viewportChanged && *remainingRefinements > 0) {
    auto candidates = collectRefineCandidates(fallbackCells);
    refineVisibleFallbacks(surface, std::move(candidates), remainingRefinements, tileTasks);
  }
}

void TileFallbackTree::rasterizeUncoveredCells(
    const Surface* surface, const std::vector<std::pair<int, int>>& fallbackCells,
    int* remainingRefinements, std::vector<DrawTask>* tileTasks) {
  std::vector<Rect> uncoveredRects = {};
  for (auto& cell : fallbackCells) {
    auto cellRect = GetClippedTileRect(cell.first, cell.second, tileSize, renderRect);
    if (hasUncoveredSubTile(cell)) {
      uncoveredRects.push_back(cellRect);
    }
  }
  // Cells with an uncovered sub-tile are rasterized with the coarsest level, because it needs the
  // fewest tiles: the cost of a tile is dominated by the layers it intersects rather than by its
  // area, and a large layer is drawn again for every tile it reaches. Smooth draws all of them in
  // this frame regardless of the budget, so a partially covered cell never flashes the background;
  // Fast spends the same budget it uses for refining the displayed fallbacks.
  if (uncoveredRects.empty()) {
    return;
  }
  auto& coarsest = coverages.back();
  auto cells = CollectMissingTreeTiles(coarsest, uncoveredRects, zoomScale, tileSize);
  if (storage->options()->tileUpdateMode == TileUpdateMode::Fast) {
    if (cells.size() > static_cast<size_t>(*remainingRefinements)) {
      cells.resize(static_cast<size_t>(*remainingRefinements));
    }
    *remainingRefinements -= static_cast<int>(
        rasterizeTiles(surface, cells, &coarsest, tileTasks, TreeTileKind::BaseOptional));
  } else {
    rasterizeTiles(surface, cells, &coarsest, tileTasks, TreeTileKind::BaseRequired);
  }
}

std::vector<TileFallbackTree::RefineCandidate> TileFallbackTree::collectRefineCandidates(
    const std::vector<std::pair<int, int>>& fallbackCells) {
  std::vector<RefineCandidate> candidates = {};
  std::unordered_set<int64_t> requested = {};
  for (auto& cell : fallbackCells) {
    auto cellRect = GetClippedTileRect(cell.first, cell.second, tileSize, renderRect);
    auto coverage = FindFinestCoverage(&coverages, cellRect, zoomScale, tileSize);
    if (coverage == nullptr || coverage == &coverages.front()) {
      continue;
    }
    auto finerIndex = static_cast<size_t>(coverage - coverages.data()) - 1;
    auto& finer = coverages[finerIndex];
    auto range = GetScaledTileRange(cellRect, zoomScale, finer.rasterScale, tileSize);
    for (auto tileY = range.startY; tileY < range.endY(); ++tileY) {
      for (auto tileX = range.startX; tileX < range.endX(); ++tileX) {
        auto packed = static_cast<int64_t>(finerIndex) << REFINE_INDEX_BITS |
                      static_cast<int64_t>(finer.indexOf(tileX, tileY));
        if (!finer.isCovered(tileX, tileY) && requested.insert(packed).second) {
          candidates.push_back({finerIndex, tileX, tileY});
        }
      }
    }
  }
  // Candidates are already sorted by distance to the mouse within each level.
  std::stable_sort(candidates.begin(), candidates.end(), CompareRefineCandidate);
  return candidates;
}

void TileFallbackTree::refineVisibleFallbacks(const Surface* surface,
                                              std::vector<RefineCandidate> candidates,
                                              int* remainingRefinements,
                                              std::vector<DrawTask>* tileTasks) {
  // The budget refines the displayed fallbacks one level at a time, coarse levels first, so the
  // screen sharpens evenly instead of one cell at a time.
  if (candidates.size() > static_cast<size_t>(*remainingRefinements)) {
    candidates.resize(static_cast<size_t>(*remainingRefinements));
  }
  std::vector<std::vector<std::pair<int, int>>> cellsByLevel(coverages.size());
  for (auto& candidate : candidates) {
    cellsByLevel[candidate.coverageIndex].emplace_back(candidate.tileX, candidate.tileY);
  }
  for (size_t i = 0; i < coverages.size(); ++i) {
    auto refined = rasterizeTiles(surface, cellsByLevel[i], &coverages[i], tileTasks);
    *remainingRefinements -= static_cast<int>(refined);
  }
}

bool TileFallbackTree::topUpChain(const Surface* surface, bool exactTilesComplete,
                                  std::vector<DrawTask>* tileTasks) {
  if (coverages.empty()) {
    return false;
  }
  const bool mayRefine = tileTasks->empty();
  const int maxTiles = std::max(storage->options()->maxTilesRefinedPerFrame, 0);
  // Once the current-scale cells are complete, the budget tops up the retained levels from the second coarsest
  // down to L. The coarsest level is left to pass 1, which draws it on the spot when a zoom
  // leaves cells uncovered.
  auto chainBudget = exactTilesComplete ? maxTiles : 0;
  size_t chainRefined = 0;
  if (mayRefine) {
    // coverages[0] is L and the last entry is the coarsest retained level.
    for (int index = static_cast<int>(coverages.size()) - 2; index >= 0 && chainBudget > 0;
         --index) {
      auto& coverage = coverages[static_cast<size_t>(index)];
      auto cells = CollectMissingTreeTiles(coverage, {renderRect}, zoomScale, tileSize);
      if (cells.empty()) {
        continue;
      }
      if (cells.size() > static_cast<size_t>(chainBudget)) {
        cells.resize(static_cast<size_t>(chainBudget));
      }
      auto refined = rasterizeTiles(surface, cells, &coverage, tileTasks);
      chainBudget -= static_cast<int>(refined);
      chainRefined += refined;
    }
  }
  // Report the state left after this frame: a skipped frame still has to keep the loop alive, and
  // a frame that filled everything has to stop it. Incomplete cells have already kept the loop
  // alive, so only a complete one needs the scan.
  bool chainPending = false;
  if (exactTilesComplete) {
    for (int index = static_cast<int>(coverages.size()) - 2; index >= 0; --index) {
      auto& coverage = coverages[static_cast<size_t>(index)];
      if (!CollectMissingTreeTiles(coverage, {renderRect}, zoomScale, tileSize).empty()) {
        chainPending = true;
        break;
      }
    }
  }
  // Keep the loop alive only while it can make progress. A budget of 0 never refines, and a pool
  // too small for the levels hands out no tile at all, so a frame that refined nothing and had no
  // other tile work would repeat itself: neither may keep the loop running. A frame with other
  // tile work still reports the chain as pending, because the next frame can refine.
  return chainPending && storage->options()->maxTilesRefinedPerFrame > 0 &&
         (chainRefined > 0 || !mayRefine);
}
}  // namespace tgfx
