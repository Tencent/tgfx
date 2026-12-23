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
#include "layers/displaylist/render/tile/TileTaskAssembler.h"
#include <algorithm>
#include <vector>
#include "core/utils/Log.h"
#include "layers/TilePool.h"
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/render/DisplayListRenderer.h"
#include "layers/displaylist/render/tile/DrawTask.h"
#include "layers/displaylist/render/tile/TileFallbackTree.h"
#include "layers/displaylist/render/tile/TileStorage.h"
#include "layers/displaylist/render/tile/TileTaskUtils.h"
#include "tgfx/core/Surface.h"

namespace tgfx {
TileTaskAssembler::TileTaskAssembler(TileStorage* storage, const DisplayListRenderParams& params,
                                     const Rect& renderBounds, float zoomScale, int fallbackLevels,
                                     const Point& mousePosition, bool viewportChanged,
                                     bool zoomingIn)
    : storage(storage), params(params), renderBounds(renderBounds), zoomScale(zoomScale),
      fallbackLevels(fallbackLevels), mousePosition(mousePosition),
      viewportChanged(viewportChanged), zoomingIn(zoomingIn) {
}

bool TileTaskAssembler::getScreenTileRange(const Surface* surface, Rect* renderRect,
                                           TileRange* range) const {
  *renderRect = GetVisibleContentRect(GetViewportRect(surface, params.contentOffset), renderBounds,
                                      zoomScale);
  if (renderRect->isEmpty()) {
    return false;
  }
  *range = GetTileRange(*renderRect, storage->options()->tileSize);
  return range->countX > 0 && range->countY > 0;
}

std::vector<DrawTask> TileTaskAssembler::assembleScreenTasks(const Surface* surface,
                                                             std::vector<Rect>* skippedRects) {
  auto renderRect = Rect::MakeEmpty();
  TileRange range = {};
  if (!getScreenTileRange(surface, &renderRect, &range)) {
    return {};
  }
  auto levelCount =
      storage->options()->tileUpdateMode != TileUpdateMode::Immediate ? fallbackLevels : 0;
  TileFallbackTree tree(storage, zoomScale, renderRect, levelCount);
  auto cells = GenerateTiles(range.startX, range.startX + range.countX, range.startY,
                             range.startY + range.countY);
  std::vector<DrawTask> screenTasks = {};
  screenTasks.reserve(cells.size());
  for (const auto& cell : cells) {
    auto state = DispatchScreenCell(storage->pool(), storage->blankTileSet(), zoomScale,
                                    storage->options()->tileSize, renderRect, cell, &screenTasks,
                                    skippedRects);
    if (state == ScreenCellState::Pending || state == ScreenCellState::Missing) {
      tree.appendFallbackTasks(cell, &screenTasks, skippedRects);
    }
  }
  return screenTasks;
}

std::vector<DrawTask> TileTaskAssembler::collectScreenTasks(const Surface* surface,
                                                            const std::vector<Rect>& dirtyRects,
                                                            std::vector<DrawTask>* tileTasks,
                                                            std::vector<Rect>* skippedRects,
                                                            bool* needsMoreFrames) {
  auto refineBudget = std::max(storage->options()->maxTilesRefinedPerFrame, 0);
  // Without any fallback level the pool cannot hold, a missing cell has nothing to show, so the
  // frame rasterizes it right away instead of leaving the background exposed.
  const auto useFallback =
      storage->options()->tileUpdateMode != TileUpdateMode::Immediate && fallbackLevels > 0;
  *needsMoreFrames = false;
  auto renderRect = Rect::MakeEmpty();
  TileRange range = {};
  if (!getScreenTileRange(surface, &renderRect, &range)) {
    return {};
  }
  const auto startX = range.startX;
  const auto startY = range.startY;
  const auto endX = range.startX + range.countX;
  const auto endY = range.startY + range.countY;

  std::vector<DrawTask> screenTasks = {};
  auto tileCount = static_cast<size_t>(range.countX) * static_cast<size_t>(range.countY);
  screenTasks.reserve(tileCount);
  // Every tile this frame needs is looked up, touched and held before the frame asks the pool for a
  // free slot. The pool evicts neither held tiles nor, as long as the capacity covers the demand,
  // the recently touched ones, which is what keeps the viewport safe without per-role quotas. Tiles
  // of an earlier zoom scale are only touched when a cell actually shows them, so a viewport with
  // many cached scales does not keep all of them alive and crowd out the new tiles. A new
  // allocation must not be added above this point.
  TileFallbackTree tree(storage, zoomScale, renderRect, useFallback ? fallbackLevels : 0);
  // A tile the pool lists but no task rasterized yet is drawn by the patch queued for it, so its
  // cell only needs something to show until then.
  std::vector<std::pair<int, int>> missingCells = {};
  missingCells.reserve(tileCount);
  std::vector<std::pair<int, int>> pendingCells = {};
  scanViewportCells(renderRect, range, &screenTasks, skippedRects, &missingCells, &pendingCells);

  std::vector<std::shared_ptr<Tile>> freeTiles = {};
  std::vector<std::pair<int, int>> dirtyCells = {};
  std::vector<bool> mandatoryCells = {};
  bool continuous = false;
  // A frame without any atlas has nothing to fall back on, so it goes straight to full resolution.
  if (missingCells.size() == tileCount) {
    freeTiles = storage->createViewportTiles(surface, startX, startY, endX, endY, useFallback);
    continuous = !freeTiles.empty();
  }
  if (continuous) {
    dirtyCells = GenerateTiles(startX, endX, startY, endY);
    // This frame fills the whole viewport at once and leaves the fallback levels empty, so keep the loop
    // alive for the frames that prepare them. Without a budget they can never be filled.
    if (useFallback && storage->options()->maxTilesRefinedPerFrame > 0) {
      *needsMoreFrames = true;
    }
  } else {
    dirtyCells.reserve(missingCells.size());
    std::vector<std::pair<int, int>> fallbackCells = {};
    classifyMissingCells(missingCells, dirtyRects, useFallback, &refineBudget, &dirtyCells,
                         &mandatoryCells, &fallbackCells);
    // Free tiles may run short; keep the dirty cells first so those repairs are not dropped.
    moveMandatoryCellsFirst(&dirtyCells, &mandatoryCells);
    // This frame draws the last missing current-scale tiles, so nothing else is left to drive the loop; keep
    // it alive for the frame that tops up the fallback levels.
    if (useFallback && !missingCells.empty() && dirtyCells.size() == missingCells.size()) {
      *needsMoreFrames = true;
    }
    if (!fallbackCells.empty()) {
      // A static frame only rasterizes while there is budget; without one these cells are selected
      // again on every frame and never rasterized, so they must not keep the loop alive.
      if (storage->options()->maxTilesRefinedPerFrame > 0) {
        *needsMoreFrames = true;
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
      DEBUG_ASSERT(tree.levelCount() == fallbackLevels);
      if (tree.topUpChain(surface, missingCells.empty(), tileTasks)) {
        *needsMoreFrames = true;
      }
    }
    freeTiles = storage->getFreeTiles(surface, dirtyCells.size());
    if (freeTiles.size() < dirtyCells.size()) {
      if (!useFallback) {
        storage->returnFreeTiles(std::move(freeTiles));
        LOGE("TileTaskAssembler::collectScreenTasks() Not enough free tiles available.");
        // A blank cell recorded above must not keep the frame on the tiled path, where nothing else
        // would be drawn. Clearing the list makes the caller fall back to a direct render.
        skippedRects->clear();
        return {};
      }
      // The next frame selects the remaining cells again, so they only need something to show now.
      // A frame that could not allocate any tile would repeat itself, so it must not ask for one.
      if (!freeTiles.empty()) {
        *needsMoreFrames = true;
      }
      for (auto i = freeTiles.size(); i < dirtyCells.size(); ++i) {
        tree.appendFallbackTasks(dirtyCells[i], &screenTasks, skippedRects);
      }
      dirtyCells.resize(freeTiles.size());
      mandatoryCells.resize(freeTiles.size());
    }
  }
  appendRasterTasks(std::move(freeTiles), range, dirtyCells, mandatoryCells, continuous,
                    useFallback, renderRect, &screenTasks, tileTasks);
  return screenTasks;
}

void TileTaskAssembler::scanViewportCells(const Rect& renderRect, const TileRange& range,
                                          std::vector<DrawTask>* screenTasks,
                                          std::vector<Rect>* skippedRects,
                                          std::vector<std::pair<int, int>>* missingCells,
                                          std::vector<std::pair<int, int>>* pendingCells) const {
  auto sortedTiles =
      GetSortedTiles(range.startX, range.startX + range.countX, range.startY,
                     range.startY + range.countY, storage->options()->tileSize, mousePosition);
  for (const auto& cell : sortedTiles) {
    auto state = DispatchScreenCell(storage->pool(), storage->blankTileSet(), zoomScale,
                                    storage->options()->tileSize, renderRect, cell, screenTasks,
                                    skippedRects);
    if (state == ScreenCellState::Pending) {
      pendingCells->push_back(cell);
    } else if (state == ScreenCellState::Missing) {
      missingCells->push_back(cell);
    }
  }
}

void TileTaskAssembler::classifyMissingCells(
    const std::vector<std::pair<int, int>>& missingCells, const std::vector<Rect>& dirtyRects,
    bool useFallback, int* refineBudget, std::vector<std::pair<int, int>>* dirtyCells,
    std::vector<bool>* mandatoryCells, std::vector<std::pair<int, int>>* fallbackCells) const {
  auto tileSize = static_cast<float>(storage->options()->tileSize);
  for (auto& cell : missingCells) {
    auto cellRect = Rect::MakeXYWH(static_cast<float>(cell.first) * tileSize,
                                   static_cast<float>(cell.second) * tileSize, tileSize, tileSize);
    if (!dirtyRects.empty() && IntersectsAnyRect(cellRect, dirtyRects)) {
      dirtyCells->push_back(cell);
      mandatoryCells->push_back(true);
    } else if (!useFallback || (!viewportChanged && *refineBudget > 0)) {
      if (useFallback) {
        (*refineBudget)--;
      }
      dirtyCells->push_back(cell);
      mandatoryCells->push_back(false);
    } else {
      fallbackCells->push_back(cell);
    }
  }
}

void TileTaskAssembler::moveMandatoryCellsFirst(std::vector<std::pair<int, int>>* dirtyCells,
                                                std::vector<bool>* mandatoryCells) {
  std::vector<std::pair<int, int>> orderedCells = {};
  std::vector<bool> orderedMandatory = {};
  orderedCells.reserve(dirtyCells->size());
  orderedMandatory.reserve(mandatoryCells->size());
  for (int pass = 0; pass < 2; ++pass) {
    const auto wantsMandatory = pass == 0;
    for (size_t i = 0; i < dirtyCells->size(); ++i) {
      if ((*mandatoryCells)[i] == wantsMandatory) {
        orderedCells.push_back((*dirtyCells)[i]);
        orderedMandatory.push_back((*mandatoryCells)[i]);
      }
    }
  }
  *dirtyCells = std::move(orderedCells);
  *mandatoryCells = std::move(orderedMandatory);
}

void TileTaskAssembler::appendRasterTasks(std::vector<std::shared_ptr<Tile>> freeTiles,
                                          const TileRange& range,
                                          const std::vector<std::pair<int, int>>& dirtyCells,
                                          const std::vector<bool>& mandatoryCells, bool continuous,
                                          bool useFallback, const Rect& renderRect,
                                          std::vector<DrawTask>* screenTasks,
                                          std::vector<DrawTask>* tileTasks) const {
  auto tileSize = storage->options()->tileSize;
  size_t tileIndex = 0;
  std::vector<std::shared_ptr<Tile>> taskTiles = {};
  taskTiles.reserve(dirtyCells.size());
  for (auto& cell : dirtyCells) {
    auto& tile = freeTiles[tileIndex++];
    tile->tileX = cell.first;
    tile->tileY = cell.second;
    taskTiles.push_back(tile);
    auto tileRect = tile->getTileRect(tileSize, &renderRect);
    screenTasks->emplace_back(tile, tileSize, tileRect);
    storage->pool()->insert({tile->tileX, tile->tileY, zoomScale}, tile);
  }
  if (continuous) {
    // If we have continuous tiles, we can draw a single rectangle for the entire area.
    auto drawRect = Rect::MakeXYWH(range.startX * tileSize, range.startY * tileSize,
                                   range.countX * tileSize, range.countY * tileSize);
    for (auto& tile : freeTiles) {
      tile->rasterized = true;
    }
    DrawTask task(std::move(freeTiles), tileSize, zoomScale, drawRect);
    tileTasks->push_back(std::move(task));
  } else {
    for (size_t i = 0; i < taskTiles.size(); ++i) {
      auto& tile = taskTiles[i];
      tile->rasterized = true;
      DrawTask task(tile, tileSize, zoomScale);
      // Without any fallback to show, a zoom-in has to draw the exact tiles or the cells keep the
      // background, so they bypass the budget in that case.
      task.setOptional(!(mandatoryCells[i] || (zoomingIn && !useFallback)));
      tileTasks->push_back(std::move(task));
    }
  }
}

}  // namespace tgfx
