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

#include "layers/displaylist/render/DisplayListTiledRenderer.h"
#include <algorithm>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "core/utils/TileSortCompareFunc.h"
#include "layers/CrossPassCache.h"
#include "layers/DrawArgs.h"
#include "layers/TilePool.h"
#include "layers/displaylist/DisplayListUtils.h"
#include "layers/displaylist/render/DisplayListDirectRenderer.h"
#include "layers/displaylist/render/tile/DrawTask.h"
#include "layers/displaylist/render/tile/TileFallbackTree.h"
#include "layers/displaylist/render/tile/TileFrameBudget.h"
#include "tgfx/layers/DisplayList.h"

namespace tgfx {
enum class ScreenCellState { Drawn, Pending, Blank, Missing };

bool TaskReferencesTile(const DrawTask& task, const std::shared_ptr<Tile>& tile) {
  const auto& tiles = task.getTiles();
  return std::find(tiles.begin(), tiles.end(), tile) != tiles.end();
}

bool TaskFullyCoversTile(const DrawTask& task, const std::shared_ptr<Tile>& tile) {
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

ScreenCellState ClassifyCell(TilePool* tilePool, const BlankTileSet* blankTiles, float zoomScale,
                             int tileX, int tileY, std::shared_ptr<Tile>* tileOut) {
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

ScreenCellState DispatchScreenCell(TilePool* tilePool, const BlankTileSet* blankTiles,
                                   float zoomScale, int tileSize, const Rect& renderRect,
                                   const std::pair<int, int>& cell,
                                   std::vector<DrawTask>* screenTasks,
                                   std::vector<Rect>* skippedRects) {
  std::shared_ptr<Tile> tile = nullptr;
  auto state = ClassifyCell(tilePool, blankTiles, zoomScale, cell.first, cell.second, &tile);
  if (state == ScreenCellState::Drawn) {
    screenTasks->emplace_back(tile, tileSize, tile->getTileRect(tileSize, &renderRect));
  } else if (state == ScreenCellState::Blank) {
    skippedRects->push_back(GetClippedTileRect(cell.first, cell.second, tileSize, renderRect));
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
      if ((tile == nullptr || !tile->drawn) && !blankTiles.contains(key)) {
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

DisplayListTiledRenderer::DisplayListTiledRenderer(const TileRenderOptions* options)
    : storage(options) {
  DEBUG_ASSERT(options != nullptr);
}

void DisplayListTiledRenderer::resetCaches() {
  storage.clear();
  pendingReplayTasks.clear();
  budgetState = {};
  needsMoreFrames = false;
}

void DisplayListTiledRenderer::handleOptionChanges() {
  auto& params = renderParams();
  const auto* options = storage.options();
  const bool hadCachedContent = storage.hasCachedContent();
  const bool precisionChanged = params.zoomScalePrecision != lastZoomScalePrecision;
  const bool resetAll = precisionChanged || params.backgroundColor != lastBackgroundColor ||
                        options->tileSize != lastTileSize;
  if (resetAll) {
    resetCaches();
  }
  if (precisionChanged) {
    lastZoomScaleInt = ChangeZoomScalePrecision(lastZoomScaleInt, lastZoomScalePrecision,
                                                params.zoomScalePrecision);
  }
  if (options->tileUpdateMode != lastTileUpdateMode) {
    storage.resetCapacity();
  }
  if (options->maxTileCount != lastMaxTileCount) {
    storage.resetCapacity();
    if (hadCachedContent && options->maxTileCount > 0 &&
        (lastMaxTileCount == 0 || options->maxTileCount < lastMaxTileCount)) {
      resetCaches();
    }
  }
  lastZoomScalePrecision = params.zoomScalePrecision;
  lastBackgroundColor = params.backgroundColor;
  lastTileSize = options->tileSize;
  lastTileUpdateMode = options->tileUpdateMode;
  lastMaxTileCount = options->maxTileCount;
}

bool DisplayListTiledRenderer::hasPendingWork() const {
  return needsMoreFrames || !pendingReplayTasks.empty();
}

int DisplayListTiledRenderer::maxTreeLevel() const {
  return ComputeMaxTreeLevel(storage.options()->minFallbackScaleInt,
                             renderParams().zoomScalePrecision);
}

int DisplayListTiledRenderer::fallbackLevelCount() const {
  auto baseLevel = GetTileLevel(
      ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision));
  auto maxLevel = maxTreeLevel();
  if (maxLevel >= baseLevel + storage.treeLevelCount()) {
    return storage.treeLevelCount();
  }
  return std::max(maxLevel - baseLevel + 1, 0);
}

void DisplayListTiledRenderer::replayPendingTasks(const Surface* surface, float zoomScale,
                                                  std::vector<DrawTask>* tileTasks) {
  if (pendingReplayTasks.empty()) {
    return;
  }
  auto pending = std::move(pendingReplayTasks);
  pendingReplayTasks.clear();
  auto pendingRect = GetViewportRect(surface, renderParams().contentOffset);
  pendingRect = GetVisibleContentRect(pendingRect, rootRenderBounds(), zoomScale);
  for (auto& entry : pending) {
    auto tile = entry.tile;
    if (tile == nullptr ||
        storage.tilePool->find({tile->tileX, tile->tileY, entry.rasterScale}) != tile) {
      continue;
    }
    auto visible = false;
    if (!pendingRect.isEmpty() && zoomScale > 0.0f) {
      auto scaledRect = pendingRect;
      auto ratio = entry.rasterScale / zoomScale;
      scaledRect.scale(ratio, ratio);
      scaledRect.roundOut();
      visible = Rect::Intersects(tile->getTileRect(storage.options()->tileSize), scaledRect);
    }
    if (!visible) {
      auto referenced = false;
      for (const auto& task : *tileTasks) {
        if (TaskReferencesTile(task, tile)) {
          referenced = true;
          break;
        }
      }
      if (!referenced) {
        storage.recycle({tile->tileX, tile->tileY, entry.rasterScale});
        continue;
      }
    }
    if (HasQueuedTileTask(*tileTasks, tile, entry.rasterScale, false)) {
      continue;
    }
    for (auto it = tileTasks->begin(); it != tileTasks->end();) {
      if (!it->coversTiles() && it->getTiles().size() == 1 && it->getTiles().front() == tile) {
        it = tileTasks->erase(it);
      } else {
        ++it;
      }
    }
    tileTasks->emplace_back(tile, storage.options()->tileSize, entry.rasterScale);
  }
}

std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>>
DisplayListTiledRenderer::captureTasksByScale(Surface* surface,
                                              const std::vector<DrawTask>& tileTasks,
                                              bool skipOptional) const {
  std::vector<std::pair<float, std::vector<size_t>>> groups = {};
  for (size_t i = 0; i < tileTasks.size(); ++i) {
    if (skipOptional && tileTasks[i].optional()) {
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
  std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>> captures = {};
  captures.reserve(groups.size());
  for (auto& group : groups) {
    auto cache = BackgroundHelper::CaptureTasks(renderParams(), surface, tileTasks, group.second,
                                                group.first);
    captures.push_back({group.first, std::move(cache)});
  }
  return captures;
}

std::unique_ptr<CrossPassCache> DisplayListTiledRenderer::captureOptionalTaskGroup(
    Surface* surface, const std::vector<DrawTask>& tileTasks, const std::vector<size_t>& order,
    size_t orderIndex, float rasterScale, const TileFrameBudget& budget,
    const std::vector<BackgroundFootprint>& frameFootprints, size_t* groupEndOut) const {
  auto groupIndices = std::vector<size_t>{order[orderIndex]};
  auto groupEnd = orderIndex + 1;
  auto groupRect = tileTasks[order[orderIndex]].tileRect();
  auto groupViewMatrix = Matrix::MakeScale(rasterScale);
  auto inverseViewMatrix = Matrix::I();
  auto canEstimate = groupViewMatrix.invert(&inverseViewMatrix);
  const auto budgetLeftUs = budget.remainingUs();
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
      estimateUs = budget.captureCostUs(BackgroundHelper::FootprintCountForRect(
          candidateRect, inverseViewMatrix, rasterScale, frameFootprints));
    }
    if (estimateUs > budgetLeftUs) {
      break;
    }
    groupRect = candidateRect;
    groupIndices.push_back(nextIndex);
    ++groupEnd;
  }
  *groupEndOut = groupEnd;
  return BackgroundHelper::CaptureTasks(renderParams(), surface, tileTasks, groupIndices,
                                        rasterScale);
}

std::vector<Rect> DisplayListTiledRenderer::onRender(Surface* surface, bool autoClear,
                                                     const std::vector<Rect>& dirtyRegions) {
  handleOptionChanges();
  if (!storage.atlases().empty() && !storage.matchesTarget(surface)) {
    resetCaches();
  }
  storage.updateCapacity(surface);
  if (lastZoomScaleInt != renderParams().zoomScaleInt) {
    storage.blankTiles->dropStaleScales(
        ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision));
  }
  auto zoomScale = ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision);
  const auto dirtyRects = dirtyRegions.empty()
                              ? std::vector<Rect>{}
                              : MapDirtyRegions(dirtyRegions, Matrix::MakeScale(zoomScale), true);
  auto tileTasks = invalidateTiles(dirtyRegions, dirtyRects,
                                   GetViewportRect(surface, renderParams().contentOffset));
  replayPendingTasks(surface, zoomScale, &tileTasks);
  std::vector<Rect> skippedRects = {};
  auto screenTasks = collectScreenTasks(surface, dirtyRects, &tileTasks, &skippedRects);
  // Skipped rects must keep the tiled path; only fall back when both are empty.
  if (screenTasks.empty() && skippedRects.empty()) {
    recycleCurrentTileTasks(tileTasks);
    return DisplayListDirectRenderer::RenderDirect(renderParams(), surface, autoClear);
  }

  const bool budgetEnabled = storage.options()->tileTimeBudget > 0.0f;
  const bool hasBackground = hasBackgroundStyle();
  const auto frameFootprints =
      budgetEnabled && hasBackground
          ? BackgroundHelper::CollectFrameFootprints(renderParams(), tileTasks)
          : std::vector<BackgroundFootprint>{};
  TileFrameBudget budget(storage.options()->tileTimeBudget, &budgetState);
  std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>> scaleCaptures = {};
  if (hasBackground) {
    scaleCaptures = captureTasksByScale(surface, tileTasks, budgetEnabled);
  }
  std::vector<std::pair<float, CrossPassCache*>> captureLookup = {};
  for (auto& scaleCapture : scaleCaptures) {
    captureLookup.push_back({scaleCapture.first, scaleCapture.second.get()});
  }
  std::vector<DrawTask> droppedTasks = {};
  auto drawnDirtyRects = drawTileTasks(tileTasks, surface, zoomScale, budget, captureLookup,
                                       &droppedTasks, hasBackground, frameFootprints);
  if (!droppedTasks.empty()) {
    recycleCurrentTileTasks(droppedTasks);
    auto onlyBase = true;
    for (const auto& task : droppedTasks) {
      if (!task.isBase()) {
        onlyBase = false;
        break;
      }
    }
    if (!onlyBase || storage.options()->maxTilesRefinedPerFrame > 0) {
      needsMoreFrames = true;
    }
    skippedRects.clear();
    screenTasks = assembleScreenTasks(surface, &skippedRects);
  }
  drawScreenTasks(std::move(screenTasks), std::move(skippedRects), surface, autoClear);
  return drawnDirtyRects;
}

std::vector<Rect> DisplayListTiledRenderer::drawTileTasks(
    const std::vector<DrawTask>& tileTasks, Surface* surface, float zoomScale,
    TileFrameBudget& frameBudget,
    const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures,
    std::vector<DrawTask>* droppedTasks, bool hasBackground,
    const std::vector<BackgroundFootprint>& frameFootprints) {
  std::vector<Rect> dirtyRects = {};
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  const bool budgetEnabled = frameBudget.enabled();
  RenderBudget renderBudget = {};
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
  SortOptionalTasksByTreeLevel(&optionalOrder, tileTasks);
  order.insert(order.end(), optionalOrder.begin(), optionalOrder.end());
  std::unique_ptr<CrossPassCache> optionalCapture = nullptr;
  float optionalCaptureScale = 0.0f;
  size_t optionalCaptureEnd = 0;
  for (size_t orderIndex = 0; orderIndex < order.size(); ++orderIndex) {
    auto taskIndex = order[orderIndex];
    const auto& task = tileTasks[taskIndex];
    auto rasterScale = task.rasterScale();
    size_t footprints = 0;
    if (task.optional() && budgetEnabled && hasBackground && !FloatNearlyZero(rasterScale) &&
        frameBudget.needsFootprintCount(task)) {
      footprints = BackgroundHelper::FootprintCountFor(task, frameFootprints);
    }
    if (!frameBudget.admitTask(task, footprints)) {
      droppedTasks->push_back(task);
      continue;
    }
    const auto startElapsed = task.isBase() ? frameBudget.elapsedUs() : 0.0;
    CrossPassCache* capture = nullptr;
    if (task.optional() && budgetEnabled) {
      if (hasBackground && !FloatNearlyZero(rasterScale)) {
        // Capture only after the budget admits the first task of a run. Consecutive optional tasks
        // of one scale share one capture, adding tiles while the union's estimated capture cost
        // fits the remaining budget so a tight budget does not pay for dropped tiles.
        const bool reusable = optionalCapture != nullptr && optionalCaptureScale == rasterScale &&
                              orderIndex < optionalCaptureEnd;
        if (!reusable) {
          size_t groupEnd = orderIndex;
          optionalCapture =
              captureOptionalTaskGroup(surface, tileTasks, order, orderIndex, rasterScale,
                                       frameBudget, frameFootprints, &groupEnd);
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
    renderBudget.expired = frameBudget.exceeded();
    borrowedCache = false;
    // Required tasks always rasterize exact caches so they need no follow-up redraw. Only optional
    // tasks may borrow a nearby cache to stay in budget, and are redrawn exactly next frame.
    auto usesBudget = budgetEnabled && task.optional();
    auto hasContent = drawTileTask(task, capture, usesBudget ? &renderBudget : nullptr,
                                   usesBudget ? &borrowedCache : nullptr);
    const bool borrowed = borrowedCache;
    // Only optional base tasks are gated by this measurement, so it must cover their capture too.
    if (task.isBase() && task.optional()) {
      const auto sampleUs = frameBudget.elapsedUs() - startElapsed;
      frameBudget.recordBaseTask(task.treeLevel(), sampleUs);
    }
    if (!hasContent && task.coversTiles()) {
      recycleBlankTiles(task);
    } else {
      for (const auto& tile : task.getTiles()) {
        tile->drawn = true;
        if (borrowed) {
          auto queued = false;
          for (auto& pending : pendingReplayTasks) {
            if (pending.tile == tile) {
              queued = true;
              break;
            }
          }
          if (!queued) {
            pendingReplayTasks.push_back({tile, rasterScale});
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
    dirtyRect.offset(renderParams().contentOffset.x, renderParams().contentOffset.y);
    if (dirtyRect.intersect(surfaceRect)) {
      dirtyRects.emplace_back(dirtyRect);
    }
  }
  frameBudget.finishFrame();
  return dirtyRects;
}

bool DisplayListTiledRenderer::getScreenTileRange(const Surface* surface, float zoomScale,
                                                  Rect* renderRect, int* startX, int* startY,
                                                  int* endX, int* endY) const {
  *renderRect = GetVisibleContentRect(GetViewportRect(surface, renderParams().contentOffset),
                                      rootRenderBounds(), zoomScale);
  if (renderRect->isEmpty()) {
    return false;
  }
  const auto tileSizeFloat = static_cast<float>(storage.options()->tileSize);
  *startX = FloatFloorToInt(renderRect->left / tileSizeFloat);
  *startY = FloatFloorToInt(renderRect->top / tileSizeFloat);
  *endX = FloatCeilToInt(renderRect->right / tileSizeFloat);
  *endY = FloatCeilToInt(renderRect->bottom / tileSizeFloat);
  return *startX < *endX && *startY < *endY;
}

std::vector<DrawTask> DisplayListTiledRenderer::assembleScreenTasks(
    const Surface* surface, std::vector<Rect>* skippedRects) {
  auto zoomScale = ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision);
  auto renderRect = Rect::MakeEmpty();
  int startX = 0;
  int startY = 0;
  int endX = 0;
  int endY = 0;
  if (!getScreenTileRange(surface, zoomScale, &renderRect, &startX, &startY, &endX, &endY)) {
    return {};
  }
  auto levelCount =
      storage.options()->tileUpdateMode != TileUpdateMode::Immediate ? fallbackLevelCount() : 0;
  TileFallbackTree tree(&storage, zoomScale, renderRect, levelCount);
  auto cells = GenerateTiles(startX, endX, startY, endY);
  std::vector<DrawTask> screenTasks = {};
  screenTasks.reserve(cells.size());
  for (const auto& cell : cells) {
    auto state = DispatchScreenCell(storage.tilePool.get(), storage.blankTiles.get(), zoomScale,
                                    storage.options()->tileSize, renderRect, cell, &screenTasks,
                                    skippedRects);
    if (state == ScreenCellState::Pending || state == ScreenCellState::Missing) {
      tree.appendFallbackTasks(cell, &screenTasks, skippedRects);
    }
  }
  return screenTasks;
}

std::vector<DrawTask> DisplayListTiledRenderer::invalidateTiles(
    const std::vector<Rect>& dirtyRegions, const std::vector<Rect>& dirtyRects,
    const Rect& viewportRect) {
  if (dirtyRegions.empty()) {
    return {};
  }
  std::vector<DrawTask> tileTasks = {};
  invalidateCachedTiles(dirtyRegions, dirtyRects, viewportRect, &tileTasks);
  invalidateBlankTiles(dirtyRegions);
  return tileTasks;
}

void DisplayListTiledRenderer::invalidateBlankTiles(const std::vector<Rect>& dirtyRegions) {
  if (storage.blankTiles->size() == 0) {
    return;
  }
  for (auto rasterScale : storage.blankTiles->scales()) {
    for (auto& dirtyRect : MapDirtyRegions(dirtyRegions, Matrix::MakeScale(rasterScale))) {
      storage.blankTiles->eraseUnderRect(rasterScale, dirtyRect, storage.options()->tileSize);
    }
  }
}

void DisplayListTiledRenderer::invalidateCachedTiles(const std::vector<Rect>& dirtyRegions,
                                                     const std::vector<Rect>& dirtyRects,
                                                     const Rect& viewportRect,
                                                     std::vector<DrawTask>* tileTasks) {
  auto zoomScale = ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision);
  for (auto& dirtyRect : dirtyRects) {
    bool continuous = false;
    auto tiles = GetTilesUnderRect(storage.tilePool.get(), zoomScale, storage.options()->tileSize,
                                   dirtyRect, &continuous);
    if (continuous && viewportRect.contains(dirtyRect)) {
      // A patch that covers whole tiles can be judged blank like a full rasterization, though the
      // task itself decides that from the area it covers.
      DrawTask task(std::move(tiles), storage.options()->tileSize, zoomScale, dirtyRect);
      tileTasks->push_back(std::move(task));
      continue;
    }
    for (auto& tile : tiles) {
      auto tileRect = tile->getTileRect(storage.options()->tileSize);
      if (!Rect::Intersects(tileRect, viewportRect)) {
        // Dirty content outside the viewport only invalidates the tile: rasterizing it now would
        // touch pixels nobody sees, while keeping it would leave stale content behind for the next
        // time it scrolls back into view.
        storage.recycle({tile->tileX, tile->tileY, zoomScale});
        continue;
      }
      auto drawRect = tileRect;
      // The unclipped dirty rect is used here so that a tile straddling the viewport edge does not
      // keep stale pixels in the part outside the viewport.
      if (drawRect.intersect(dirtyRect)) {
        DrawTask task(tile, storage.options()->tileSize, zoomScale, drawRect);
        tileTasks->push_back(std::move(task));
      }
    }
  }
  // A tile still waiting for its first rasterization is not returned by the query above, so a dirty
  // region over it has to promote the full redraw to mandatory explicitly. Walking the pool's keys
  // instead of the cells of each dirty rect keeps a huge dirty region from turning into millions of
  // lookups when only a few tiles exist.
  for (auto& key : storage.tilePool->keys()) {
    if (key.rasterScale != zoomScale) {
      continue;
    }
    auto tile = storage.tilePool->find(key);
    if (tile == nullptr || tile->drawn) {
      continue;
    }
    auto tileRect = tile->getTileRect(storage.options()->tileSize);
    if (!Rect::Intersects(tileRect, viewportRect) || !IntersectsAnyRect(tileRect, dirtyRects)) {
      continue;
    }
    if (HasQueuedTileTask(*tileTasks, tile, zoomScale, true)) {
      continue;
    }
    tile->rasterized = true;
    DrawTask task(tile, storage.options()->tileSize, zoomScale);
    tileTasks->push_back(std::move(task));
  }
  if (storage.tilePool->size() == 0) {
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
      CoversRect(*storage.tilePool, *storage.blankTiles, zoomScale, storage.options()->tileSize,
                 GetVisibleContentRect(viewportRect, rootRenderBounds(), zoomScale));
  auto baseLevel = GetTileLevel(zoomScale);
  const auto fallbackLevels = fallbackLevelCount();
  struct ScaleDirtyRects {
    std::vector<Rect> dirtyRects = {};
    Rect viewportRect = {};
  };
  std::unordered_map<float, ScaleDirtyRects> rectsByScale = {};
  std::vector<TileKey> dirtyKeys = {};
  for (auto& key : storage.tilePool->keys()) {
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
    auto tileRect = Rect::MakeXYWH(key.tileX * storage.options()->tileSize,
                                   key.tileY * storage.options()->tileSize,
                                   storage.options()->tileSize, storage.options()->tileSize);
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
    auto tile = storage.tilePool->find(key);
    if (tile == nullptr || !tile->drawn) {
      continue;
    }
    for (auto& dirtyRect : rects.dirtyRects) {
      auto drawRect = tileRect;
      if (drawRect.intersect(dirtyRect)) {
        DrawTask task(tile, storage.options()->tileSize, key.rasterScale, drawRect);
        tileTasks->push_back(std::move(task));
      }
    }
  }
  for (auto& key : dirtyKeys) {
    storage.recycle(key);
  }
}

void DisplayListTiledRenderer::recycleCurrentTileTasks(const std::vector<DrawTask>& tileTasks) {
  for (auto& task : tileTasks) {
    for (auto& tile : task.getTiles()) {
      storage.recycle({tile->tileX, tile->tileY, task.rasterScale()});
    }
  }
}

void DisplayListTiledRenderer::recycleBlankTiles(const DrawTask& task) {
  auto zoomScale = ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision);
  for (auto& tile : task.getTiles()) {
    TileKey key = {tile->tileX, tile->tileY, task.rasterScale()};
    if (!storage.recycle(key)) {
      continue;
    }
    // The slot stays valid for the rest of this frame: it is only rewritten when a later frame
    // takes it from the free list.
    storage.blankTiles->insert(key, zoomScale);
  }
}

std::vector<DrawTask> DisplayListTiledRenderer::collectScreenTasks(
    const Surface* surface, const std::vector<Rect>& dirtyRects, std::vector<DrawTask>* tileTasks,
    std::vector<Rect>* skippedRects) {
  auto refineBudget = std::max(storage.options()->maxTilesRefinedPerFrame, 0);
  const auto fallbackLevels = fallbackLevelCount();
  // Without any fallback level the pool cannot hold, a missing cell has nothing to show, so the
  // frame rasterizes it right away instead of leaving the background exposed.
  const auto useFallback =
      storage.options()->tileUpdateMode != TileUpdateMode::Immediate && fallbackLevels > 0;
  // Grid tiles drawn while the viewport moves are often stale by the next frame, so a moving
  // viewport spends the budget on tree tiles, which stay valid across zoom scales.
  const auto viewportChanged = lastContentOffset != renderParams().contentOffset ||
                               lastZoomScaleInt != renderParams().zoomScaleInt;
  const auto zoomingIn = renderParams().zoomScaleInt > lastZoomScaleInt;
  if (viewportChanged) {
    updateMousePosition();
    lastContentOffset = renderParams().contentOffset;
    lastZoomScaleInt = renderParams().zoomScaleInt;
  }
  needsMoreFrames = false;
  auto zoomScale = ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision);
  auto renderRect = Rect::MakeEmpty();
  int startX = 0;
  int startY = 0;
  int endX = 0;
  int endY = 0;
  if (!getScreenTileRange(surface, zoomScale, &renderRect, &startX, &startY, &endX, &endY)) {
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
  TileFallbackTree tree(&storage, zoomScale, renderRect, useFallback ? fallbackLevels : 0);
  std::vector<std::pair<int, int>> missingCells = {};
  missingCells.reserve(tileCount);
  // A tile the pool lists but no task rasterized yet is drawn by the patch queued for it, so its
  // cell only needs something to show until then.
  std::vector<std::pair<int, int>> pendingCells = {};
  auto sortedTiles =
      GetSortedTiles(startX, endX, startY, endY, storage.options()->tileSize, mousePosition);
  for (const auto& cell : sortedTiles) {
    auto state = DispatchScreenCell(storage.tilePool.get(), storage.blankTiles.get(), zoomScale,
                                    storage.options()->tileSize, renderRect, cell, &screenTasks,
                                    skippedRects);
    if (state == ScreenCellState::Pending) {
      pendingCells.push_back(cell);
    } else if (state == ScreenCellState::Missing) {
      missingCells.push_back(cell);
    }
  }

  std::vector<std::shared_ptr<Tile>> freeTiles = {};
  std::vector<std::pair<int, int>> dirtyCells = {};
  std::vector<bool> mandatoryCells = {};
  bool continuous = false;
  // A frame without any atlas has nothing to fall back on, so it goes straight to full resolution.
  if (missingCells.size() == tileCount) {
    freeTiles = storage.createViewportTiles(surface, startX, startY, endX, endY, useFallback);
    continuous = !freeTiles.empty();
  }
  if (continuous) {
    dirtyCells = GenerateTiles(startX, endX, startY, endY);
    // This frame fills the whole grid at once and leaves the fallback levels empty, so keep the loop
    // alive for the frames that prepare them. Without a budget they can never be filled.
    if (useFallback && storage.options()->maxTilesRefinedPerFrame > 0) {
      needsMoreFrames = true;
    }
  } else {
    dirtyCells.reserve(missingCells.size());
    std::vector<std::pair<int, int>> fallbackCells = {};
    for (auto& cell : missingCells) {
      auto cellRect = Rect::MakeXYWH(static_cast<float>(cell.first * storage.options()->tileSize),
                                     static_cast<float>(cell.second * storage.options()->tileSize),
                                     static_cast<float>(storage.options()->tileSize),
                                     static_cast<float>(storage.options()->tileSize));
      if (!dirtyRects.empty() && IntersectsAnyRect(cellRect, dirtyRects)) {
        dirtyCells.push_back(cell);
        mandatoryCells.push_back(true);
      } else if (!useFallback || (!viewportChanged && refineBudget > 0)) {
        if (useFallback) {
          refineBudget--;
        }
        dirtyCells.push_back(cell);
        mandatoryCells.push_back(false);
      } else {
        fallbackCells.push_back(cell);
      }
    }
    // Free tiles may run short; keep the dirty cells first so those repairs are not dropped.
    {
      std::vector<std::pair<int, int>> orderedCells = {};
      std::vector<bool> orderedMandatory = {};
      orderedCells.reserve(dirtyCells.size());
      orderedMandatory.reserve(dirtyCells.size());
      for (int pass = 0; pass < 2; ++pass) {
        const auto wantsMandatory = pass == 0;
        for (size_t i = 0; i < dirtyCells.size(); ++i) {
          if (mandatoryCells[i] == wantsMandatory) {
            orderedCells.push_back(dirtyCells[i]);
            orderedMandatory.push_back(mandatoryCells[i]);
          }
        }
      }
      dirtyCells = std::move(orderedCells);
      mandatoryCells = std::move(orderedMandatory);
    }
    // This frame draws the last missing grid tiles, so nothing else is left to drive the loop; keep
    // it alive for the frame that tops up the fallback levels.
    if (useFallback && !missingCells.empty() && dirtyCells.size() == missingCells.size()) {
      needsMoreFrames = true;
    }
    if (!fallbackCells.empty()) {
      // A static frame only rasterizes while there is budget; without one these grids are selected
      // again on every frame and never rasterized, so they must not keep the loop alive.
      if (storage.options()->maxTilesRefinedPerFrame > 0) {
        needsMoreFrames = true;
      }
      tree.rasterizeFallbackTiles(surface, fallbackCells, viewportChanged, &refineBudget,
                                  tileTasks);
      // The passes above may have added tiles, so the coverage is queried again: the finest
      // complete level is displayed, cells it misses show a tile of an earlier scale, and the rest
      // fall back to the background.
      for (auto& cell : fallbackCells) {
        tree.appendFallbackTasks(cell, &screenTasks, skippedRects);
      }
    }
    // A pending cell has its exact tile queued for this frame, so it only needs something to show
    // until that tile lands; neither pass rasterizes a fallback level for it.
    for (auto& cell : pendingCells) {
      tree.appendFallbackTasks(cell, &screenTasks, skippedRects);
    }
    // Every viewport cell has its exact tile, so the screen is sharp and the budget can top up the
    // coarser fallback levels. A zoom-in remaps them onto the coarser levels of the next frame;
    // without them that zoom has to rasterize a fallback level on the spot. A frame that already has
    // other tile work only reports what is left, so the loop keeps running until the levels are
    // full.
    if (useFallback) {
      DEBUG_ASSERT(tree.levelCount() == fallbackLevelCount());
      if (tree.topUpChain(surface, missingCells.empty(), tileTasks)) {
        needsMoreFrames = true;
      }
    }
    freeTiles = storage.getFreeTiles(surface, dirtyCells.size());
    if (freeTiles.size() < dirtyCells.size()) {
      if (!useFallback) {
        storage.emptyTiles.insert(storage.emptyTiles.end(), freeTiles.begin(), freeTiles.end());
        LOGE("DisplayListTiledRenderer::collectScreenTasks() Not enough free tiles available.");
        // A blank cell recorded above must not keep the frame on the tiled path, where nothing else
        // would be drawn. Clearing the list makes the caller fall back to a direct render.
        skippedRects->clear();
        return {};
      }
      // The next frame selects the remaining grids again, so they only need something to show now.
      // A frame that could not allocate any tile would repeat itself, so it must not ask for one.
      if (!freeTiles.empty()) {
        needsMoreFrames = true;
      }
      for (auto i = freeTiles.size(); i < dirtyCells.size(); ++i) {
        tree.appendFallbackTasks(dirtyCells[i], &screenTasks, skippedRects);
      }
      dirtyCells.resize(freeTiles.size());
      mandatoryCells.resize(freeTiles.size());
    }
  }
  size_t tileIndex = 0;
  std::vector<std::shared_ptr<Tile>> taskTiles = {};
  taskTiles.reserve(dirtyCells.size());
  for (auto& cell : dirtyCells) {
    auto& tile = freeTiles[tileIndex++];
    tile->tileX = cell.first;
    tile->tileY = cell.second;
    taskTiles.push_back(tile);
    auto tileRect = tile->getTileRect(storage.options()->tileSize, &renderRect);
    screenTasks.emplace_back(tile, storage.options()->tileSize, tileRect);
    storage.tilePool->insert({tile->tileX, tile->tileY, zoomScale}, tile);
  }
  if (continuous) {
    // If we have continuous tiles, we can draw a single rectangle for the entire area.
    auto drawRect =
        Rect::MakeXYWH(startX * storage.options()->tileSize, startY * storage.options()->tileSize,
                       (endX - startX) * storage.options()->tileSize,
                       (endY - startY) * storage.options()->tileSize);
    for (auto& tile : freeTiles) {
      tile->rasterized = true;
    }
    DrawTask task(std::move(freeTiles), storage.options()->tileSize, zoomScale, drawRect);
    tileTasks->push_back(std::move(task));
  } else {
    for (size_t i = 0; i < taskTiles.size(); ++i) {
      auto& tile = taskTiles[i];
      tile->rasterized = true;
      DrawTask task(tile, storage.options()->tileSize, zoomScale);
      // Without any fallback to show, a zoom-in has to draw the exact tiles or the cells keep the
      // background, so they bypass the budget in that case.
      task.setOptional(!(mandatoryCells[i] || (zoomingIn && !useFallback)));
      tileTasks->push_back(std::move(task));
    }
  }
  return screenTasks;
}

bool DisplayListTiledRenderer::drawTileTask(const DrawTask& task, CrossPassCache* crossPassCache,
                                            RenderBudget* renderBudget, bool* borrowedCache) const {
  auto* surface = storage.atlas(task.sourceIndex());
  DEBUG_ASSERT(surface != nullptr);
  auto canvas = surface->getCanvas();
  AutoCanvasRestore autoRestore(canvas);
  Matrix viewMatrix = Matrix::I();
  Rect clipRect = {};
  GetTileDrawGeometry(task, &viewMatrix, &clipRect);
  return drawRootLayer(surface, clipRect, viewMatrix, true, crossPassCache, true, renderBudget,
                       borrowedCache);
}

void DisplayListTiledRenderer::drawScreenTasks(std::vector<DrawTask> screenTasks,
                                               std::vector<Rect> skippedRects, Surface* surface,
                                               bool autoClear) const {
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
  canvas->setMatrix(
      Matrix::MakeTrans(renderParams().contentOffset.x, renderParams().contentOffset.y));
  Rect tileRect = {};
  for (auto& task : screenTasks) {
    const auto& atlasSurface = storage.atlas(task.sourceIndex());
    DEBUG_ASSERT(atlasSurface != nullptr);
    for (auto& tile : task.getTiles()) {
      if (!tile->rasterized) {
        LOGE(
            "DisplayListTiledRenderer::drawScreenTasks() Tile (%d, %d) at scale %g of atlas %zu "
            "was never "
            "rasterized.",
            tile->tileX, tile->tileY, task.rasterScale(), tile->sourceIndex);
        DEBUG_ASSERT(false);
      }
    }
    auto image = atlasSurface->makeImageSnapshot();
    if (image == nullptr) {
      LOGE(
          "DisplayListTiledRenderer::drawScreenTasks() Atlas %zu has no snapshot, so the tile at "
          "(%d, %d) is "
          "left unpainted.",
          task.sourceIndex(), task.getTiles().front()->tileX, task.getTiles().front()->tileY);
    }
    auto& sampling = task.identityScale() ? nearestSampling : linearSampling;
    canvas->drawImageRect(image, task.sourceRect(), task.tileRect(), sampling, &paint,
                          SrcRectConstraint::Strict, &task.strictRect());
    tileRect.join(task.tileRect());
  }

  auto screenRect = Rect::MakeWH(surface->width(), surface->height());
  screenRect.offset(-renderParams().contentOffset.x, -renderParams().contentOffset.y);

  paint.setColor(renderParams().backgroundColor);
  for (auto& rect : skippedRects) {
    canvas->drawRect(rect, paint);
    tileRect.join(rect);
  }

  if (tileRect.contains(screenRect)) {
    return;
  }

  const auto currentZoomScale =
      ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision);
  auto renderBounds = rootRenderBounds();
  renderBounds.scale(currentZoomScale, currentZoomScale);
  renderBounds.roundOut();
  // Clip to render bounds because fallback tiles may extend beyond content due to roundOut.
  tileRect.intersect(renderBounds);

  paint.setColor(renderParams().backgroundColor);
  auto backgroundRect = GetNonIntersectingRects(screenRect, tileRect);
  for (auto& rect : backgroundRect) {
    canvas->drawRect(rect, paint);
  }
}

void DisplayListTiledRenderer::updateMousePosition() {
  if (lastZoomScaleInt == renderParams().zoomScaleInt) {
    mousePosition += (lastContentOffset - renderParams().contentOffset);
    return;
  }

  const auto scale =
      ToZoomScaleFloat(renderParams().zoomScaleInt, renderParams().zoomScalePrecision) /
      ToZoomScaleFloat(lastZoomScaleInt, renderParams().zoomScalePrecision);
  DEBUG_ASSERT(scale != 1.0f);
  const auto invScaleFactor = 1.0f / (1.0f - scale);
  mousePosition = (renderParams().contentOffset - lastContentOffset * scale) * invScaleFactor;
  mousePosition -= renderParams().contentOffset;
}
}  // namespace tgfx
