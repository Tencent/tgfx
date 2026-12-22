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

#include "layers/displaylist/TileFallbackTree.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include "core/utils/MathExtra.h"
#include "layers/displaylist/DisplayListUtils.h"
#include "layers/displaylist/DrawTask.h"
#include "layers/displaylist/TileGridUtils.h"

namespace tgfx {
static TreeLevelCoverage* FindFinestCoverage(std::vector<TreeLevelCoverage>* coverages,
                                             const Rect& zoomRect, int tileSize);

// The size of the cells a tile is split into when it is filled from the tiles of another scale.
static constexpr int FALLBACK_GRID_SIZE = 64;
// How many of the scales the pool holds are tried when a cell is filled from another scale. The
// closest ones are the sharpest, and every further scale multiplies the pool lookups.
static constexpr size_t MAX_FALLBACK_SCALES = 4;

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

static std::vector<FallbackScale> CollectFallbackScales(
    const TilePool* tilePool, float zoomScale, const Rect& renderRect, int tileSize,
    const std::vector<TreeLevelCoverage>& coverages);

TileFallbackTree::TileFallbackTree(TileStorage* storage, float zoomScale, const Rect& renderRect,
                                   int levelCount)
    : _storage(storage), _tilePool(storage->tilePool.get()), _zoomScale(zoomScale),
      _tileSize(storage->options()->tileSize), _renderRect(renderRect) {
  if (levelCount > 0) {
    _coverages = CollectTreeCoverages(_tilePool, storage->blankTiles.get(), zoomScale, renderRect,
                                      _tileSize, levelCount);
  }
  _fallbackScales = CollectFallbackScales(_tilePool, zoomScale, renderRect, _tileSize, _coverages);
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

static bool ScaleRangeAvailable(const FallbackScale& scale, const TilePool* tilePool,
                                const TileRange& range) {
  for (auto tileY = range.startY; tileY < range.startY + range.countY; ++tileY) {
    for (auto tileX = range.startX; tileX < range.startX + range.countX; ++tileX) {
      auto tile = tilePool->find({tileX, tileY, scale.rasterScale});
      if (tile == nullptr || !tile->drawn) {
        return false;
      }
    }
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
    if (!ScaleFullyCoversRect(scale, zoomScale, subCellRect, tileSize, &range) ||
        !ScaleRangeAvailable(scale, tilePool, range)) {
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

// Returns true when the drawn tiles of one fallback scale fully cover the whole sub-cell and are
// still held drawn by the pool.
static bool HasSubCellScaleCoverage(const std::vector<FallbackScale>& scales,
                                    const TilePool* tilePool, float zoomScale,
                                    const Rect& subCellRect, int tileSize) {
  for (const auto& scale : scales) {
    TileRange range = {};
    if (ScaleFullyCoversRect(scale, zoomScale, subCellRect, tileSize, &range) &&
        ScaleRangeAvailable(scale, tilePool, range)) {
      return true;
    }
  }
  return false;
}

// Resolves one cell of the zoom grid from the collected coverages and fallback scales. With checkOnly
// set it only reports whether any visible part of the cell has nothing to draw, returning early on
// the first uncovered sub-cell. Otherwise it appends the tasks and background rects for the cell.
bool TileFallbackTree::resolveCellFallback(int tileX, int tileY, std::vector<DrawTask>* tasks,
                                           std::vector<Rect>* backgroundRects, bool checkOnly) {
  SubCellGrid subCells(tileX, tileY, _tileSize, _renderRect);
  if (subCells.cellRect.isEmpty()) {
    return false;
  }
  const auto& cellRect = subCells.cellRect;
  if (_coverages.empty()) {
    if (_fallbackScales.empty()) {
      if (!checkOnly) {
        backgroundRects->push_back(cellRect);
      }
      return true;
    }
    if (!checkOnly && AppendSubCellScaleTasks(_fallbackScales, _tilePool, _zoomScale, cellRect,
                                              _tileSize, tasks)) {
      return false;
    }
  } else {
    auto coverage = FindFinestCoverage(&_coverages, cellRect, _tileSize);
    if (checkOnly) {
      if (coverage != nullptr) {
        return false;
      }
    } else if (coverage == &_coverages.front()) {
      AppendFallbackScreenTasks(coverage, cellRect, _tileSize, tasks, backgroundRects);
      return false;
    }
  }
  for (int gridY = 0; gridY < subCells.count; gridY++) {
    for (int gridX = 0; gridX < subCells.count; gridX++) {
      auto subCellRect = subCells.subCellRect(gridX, gridY);
      if (!subCellRect.intersect(subCells.renderRect)) {
        continue;
      }
      if (auto coverage = FindFinestCoverage(&_coverages, subCellRect, _tileSize)) {
        if (!checkOnly) {
          AppendFallbackScreenTasks(coverage, subCellRect, _tileSize, tasks, backgroundRects);
        }
      } else if (checkOnly) {
        if (!HasSubCellScaleCoverage(_fallbackScales, _tilePool, _zoomScale, subCellRect,
                                     _tileSize)) {
          return true;
        }
      } else if (!AppendSubCellScaleTasks(_fallbackScales, _tilePool, _zoomScale, subCellRect,
                                          _tileSize, tasks)) {
        backgroundRects->push_back(subCellRect);
      }
    }
  }
  return false;
}

bool TileFallbackTree::hasUncoveredSubCell(const std::pair<int, int>& grid) {
  return resolveCellFallback(grid.first, grid.second, nullptr, nullptr, true);
}

void TileFallbackTree::appendFallbackTasks(const std::pair<int, int>& grid,
                                           std::vector<DrawTask>* tasks,
                                           std::vector<Rect>* backgroundRects) {
  resolveCellFallback(grid.first, grid.second, tasks, backgroundRects, false);
}

struct RefineCandidate {
  size_t coverageIndex = 0;
  int tileX = 0;
  int tileY = 0;
};

static bool CompareRefineCandidate(const RefineCandidate& a, const RefineCandidate& b) {
  return a.coverageIndex > b.coverageIndex;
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

size_t TileFallbackTree::rasterizeTiles(const Surface* surface,
                                        const std::vector<std::pair<int, int>>& cells,
                                        TreeLevelCoverage* coverage,
                                        std::vector<DrawTask>* tileTasks, bool base,
                                        bool required) {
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
    auto existing = _tilePool->find(key);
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
  auto treeTiles = _storage->getFreeTiles(surface, newCells.size());
  for (size_t i = 0; i < treeTiles.size(); ++i) {
    auto& tile = treeTiles[i];
    tile->tileX = newCells[i].first;
    tile->tileY = newCells[i].second;
    _tilePool->insert({tile->tileX, tile->tileY, coverage->rasterScale}, tile);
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

void TileFallbackTree::rasterizeFallbackTiles(const Surface* surface,
                                              const std::vector<std::pair<int, int>>& fallbackGrids,
                                              bool viewportChanged, int* refineBudget,
                                              std::vector<DrawTask>* tileTasks) {
  if (fallbackGrids.empty() || _coverages.empty()) {
    return;
  }
  std::vector<Rect> uncoveredRects = {};
  for (auto& grid : fallbackGrids) {
    auto gridRect = GetClippedGridRect(grid, _tileSize, _renderRect);
    if (hasUncoveredSubCell(grid)) {
      uncoveredRects.push_back(gridRect);
    }
  }
  // Pass 1: cells with an uncovered sub-cell are rasterized with the coarsest level, because it
  // needs the fewest tiles: the cost of a tile is dominated by the layers it intersects rather
  // than by its area, and a large layer is drawn again for every tile it reaches. Smooth draws
  // all of them in this frame regardless of the budget, so a partially covered cell never
  // flashes the background; Fast spends the same budget it uses for pass 2.
  if (!uncoveredRects.empty()) {
    auto& coarsest = _coverages.back();
    auto cells = CollectMissingTreeTiles(coarsest, uncoveredRects, _tileSize);
    if (_storage->options()->tileUpdateMode == TileUpdateMode::Fast) {
      if (cells.size() > static_cast<size_t>(*refineBudget)) {
        cells.resize(static_cast<size_t>(*refineBudget));
      }
      *refineBudget -= static_cast<int>(rasterizeTiles(surface, cells, &coarsest, tileTasks, true));
    } else {
      rasterizeTiles(surface, cells, &coarsest, tileTasks, true, true);
    }
  }
  // Pass 2: the budget refines the displayed fallbacks one level at a time, coarse levels first,
  // so the screen sharpens evenly instead of one cell at a time.
  if (viewportChanged && *refineBudget > 0) {
    std::vector<RefineCandidate> candidates = {};
    std::unordered_set<int64_t> requested = {};
    for (auto& grid : fallbackGrids) {
      auto gridRect = GetClippedGridRect(grid, _tileSize, _renderRect);
      auto coverage = FindFinestCoverage(&_coverages, gridRect, _tileSize);
      if (coverage == nullptr || coverage == &_coverages.front()) {
        continue;
      }
      auto finerIndex = static_cast<size_t>(coverage - _coverages.data()) - 1;
      auto& finer = _coverages[finerIndex];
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
    if (candidates.size() > static_cast<size_t>(*refineBudget)) {
      candidates.resize(static_cast<size_t>(*refineBudget));
    }
    std::vector<std::vector<std::pair<int, int>>> cellsByLevel(_coverages.size());
    for (auto& candidate : candidates) {
      cellsByLevel[candidate.coverageIndex].emplace_back(candidate.tileX, candidate.tileY);
    }
    for (size_t i = 0; i < _coverages.size(); ++i) {
      auto refined = rasterizeTiles(surface, cellsByLevel[i], &_coverages[i], tileTasks);
      *refineBudget -= static_cast<int>(refined);
    }
  }
}

TileFallbackTree::ChainResult TileFallbackTree::topUpChain(const Surface* surface,
                                                           bool gridComplete,
                                                           std::vector<DrawTask>* tileTasks) {
  ChainResult result = {};
  if (_coverages.empty()) {
    return result;
  }
  const bool mayRefine = tileTasks->empty();
  const int maxTiles = std::max(_storage->options()->maxTilesRefinedPerFrame, 0);
  // Once the grid is complete, the budget tops up the retained levels from the second coarsest
  // down to L. The coarsest level is left to pass 1, which draws it on the spot when a zoom
  // leaves cells uncovered.
  auto chainBudget = gridComplete ? maxTiles : 0;
  size_t chainRefined = 0;
  if (mayRefine) {
    // coverages[0] is L and the last entry is the coarsest retained level.
    for (int index = static_cast<int>(_coverages.size()) - 2; index >= 0 && chainBudget > 0;
         --index) {
      auto& coverage = _coverages[static_cast<size_t>(index)];
      auto cells = CollectMissingTreeTiles(coverage, {_renderRect}, _tileSize);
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
  // a frame that filled everything has to stop it. An incomplete grid has already kept the loop
  // alive, so only a complete one needs the scan.
  bool chainPending = false;
  if (gridComplete) {
    for (int index = static_cast<int>(_coverages.size()) - 2; index >= 0; --index) {
      auto& coverage = _coverages[static_cast<size_t>(index)];
      if (!CollectMissingTreeTiles(coverage, {_renderRect}, _tileSize).empty()) {
        chainPending = true;
        break;
      }
    }
  }
  // Keep the loop alive only while it can make progress. A budget of 0 never refines, and a pool
  // too small for the levels hands out no tile at all, so a frame that refined nothing and had no
  // other tile work would repeat itself: neither may keep the loop running. A frame with other
  // tile work still reports the chain as pending, because the next frame can refine.
  result.keepAlive = chainPending && _storage->options()->maxTilesRefinedPerFrame > 0 &&
                     (chainRefined > 0 || !mayRefine);
  return result;
}
}  // namespace tgfx
