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
#include "layers/displaylist/render/tile/TileInvalidator.h"
#include <unordered_map>
#include <utility>
#include <vector>
#include "core/utils/MathExtra.h"
#include "layers/TilePool.h"
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/ZoomScaleUtils.h"
#include "layers/displaylist/render/tile/DrawTask.h"
#include "layers/displaylist/render/tile/TileStorage.h"
#include "layers/displaylist/render/tile/TileTaskUtils.h"
#include "tgfx/core/Matrix.h"

namespace tgfx {
TileInvalidator::TileInvalidator(TileStorage* storage, float zoomScale, const Rect& renderBounds,
                                 int fallbackLevels)
    : storage(storage), zoomScale(zoomScale), renderBounds(renderBounds),
      fallbackLevels(fallbackLevels) {
}

std::vector<DrawTask> TileInvalidator::invalidateTiles(const std::vector<Rect>& dirtyRegions,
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

void TileInvalidator::invalidateBlankTiles(const std::vector<Rect>& dirtyRegions) {
  if (storage->blankTileSet()->size() == 0) {
    return;
  }
  for (auto rasterScale : storage->blankTileSet()->scales()) {
    for (auto& dirtyRect : MapDirtyRegions(dirtyRegions, Matrix::MakeScale(rasterScale))) {
      storage->blankTileSet()->eraseUnderRect(rasterScale, dirtyRect, storage->options()->tileSize);
    }
  }
}

void TileInvalidator::invalidateCachedTiles(const std::vector<Rect>& dirtyRegions,
                                            const std::vector<Rect>& dirtyRects,
                                            const Rect& viewportRect,
                                            std::vector<DrawTask>* tileTasks) {
  patchCachedTiles(dirtyRects, viewportRect, tileTasks);
  promotePendingTiles(dirtyRects, viewportRect, tileTasks);
  if (storage->pool()->size() == 0) {
    return;
  }
  invalidateOtherScaleTiles(dirtyRegions, viewportRect, tileTasks);
}

void TileInvalidator::patchCachedTiles(const std::vector<Rect>& dirtyRects,
                                       const Rect& viewportRect, std::vector<DrawTask>* tileTasks) {
  for (auto& dirtyRect : dirtyRects) {
    bool continuous = false;
    auto tiles = GetTilesUnderRect(storage->pool(), zoomScale, storage->options()->tileSize,
                                   dirtyRect, &continuous);
    if (continuous && viewportRect.contains(dirtyRect)) {
      // A patch that covers whole tiles can be judged blank like a full rasterization, though the
      // task itself decides that from the area it covers.
      DrawTask task(std::move(tiles), storage->options()->tileSize, zoomScale, dirtyRect);
      tileTasks->push_back(std::move(task));
      continue;
    }
    for (auto& tile : tiles) {
      auto tileRect = tile->getTileRect(storage->options()->tileSize);
      if (!Rect::Intersects(tileRect, viewportRect)) {
        // Dirty content outside the viewport only invalidates the tile: rasterizing it now would
        // touch pixels nobody sees, while keeping it would leave stale content behind for the next
        // time it scrolls back into view.
        storage->recycle({tile->tileX, tile->tileY, zoomScale});
        continue;
      }
      auto drawRect = tileRect;
      // The unclipped dirty rect is used here so that a tile straddling the viewport edge does not
      // keep stale pixels in the part outside the viewport.
      if (drawRect.intersect(dirtyRect)) {
        DrawTask task(tile, storage->options()->tileSize, zoomScale, drawRect);
        tileTasks->push_back(std::move(task));
      }
    }
  }
}

void TileInvalidator::promotePendingTiles(const std::vector<Rect>& dirtyRects,
                                          const Rect& viewportRect,
                                          std::vector<DrawTask>* tileTasks) {
  // A tile still waiting for its first rasterization is not returned by the query above, so a dirty
  // region over it has to promote the full redraw to mandatory explicitly. Walking the pool's keys
  // instead of the cells of each dirty rect keeps a huge dirty region from turning into millions of
  // lookups when only a few tiles exist.
  for (auto& key : storage->pool()->keys()) {
    if (key.rasterScale != zoomScale) {
      continue;
    }
    auto tile = storage->pool()->find(key);
    if (tile == nullptr || tile->drawn) {
      continue;
    }
    auto tileRect = tile->getTileRect(storage->options()->tileSize);
    if (!Rect::Intersects(tileRect, viewportRect) || !IntersectsAnyRect(tileRect, dirtyRects)) {
      continue;
    }
    if (HasQueuedTileTask(*tileTasks, tile, zoomScale, true)) {
      continue;
    }
    tile->rasterized = true;
    DrawTask task(tile, storage->options()->tileSize, zoomScale);
    tileTasks->push_back(std::move(task));
  }
}

void TileInvalidator::invalidateOtherScaleTiles(const std::vector<Rect>& dirtyRegions,
                                                const Rect& viewportRect,
                                                std::vector<DrawTask>* tileTasks) {
  // A scale other than the current one is a fallback level or a kept scale of an earlier zoom. It
  // is invisible while the current scale covers every cell of the viewport, so a dirty region can
  // drop it there: the finer levels are rebuilt by the chain top-up, and a kept scale waits for a
  // zoom to show it again. While the current scale still has holes, the uncovered cells show a
  // level inside the fallback window, which can be finer than the coarsest one when that one only
  // covers part of the viewport or has not been rasterized, so every level of the window that
  // reaches the viewport is patched in place instead. A tile of a kept scale is dropped whatever
  // the frame shows: rasterizing it again costs a tile at nearly the current scale, and the cell
  // shows the background only until its exact tile fills in.
  auto currentCoversViewport = CoversRect(
      *storage->pool(), *storage->blankTileSet(), zoomScale, storage->options()->tileSize,
      GetVisibleContentRect(viewportRect, renderBounds, zoomScale));
  auto baseLevel = GetTileLevel(zoomScale);
  struct ScaleDirtyRects {
    std::vector<Rect> dirtyRects = {};
    Rect viewportRect = {};
  };
  std::unordered_map<float, ScaleDirtyRects> rectsByScale = {};
  std::vector<TileKey> dirtyKeys = {};
  for (auto& key : storage->pool()->keys()) {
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
    auto tileRect = Rect::MakeXYWH(key.tileX * storage->options()->tileSize,
                                   key.tileY * storage->options()->tileSize,
                                   storage->options()->tileSize, storage->options()->tileSize);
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
    auto tile = storage->pool()->find(key);
    if (tile == nullptr || !tile->drawn) {
      continue;
    }
    for (auto& dirtyRect : rects.dirtyRects) {
      auto drawRect = tileRect;
      if (drawRect.intersect(dirtyRect)) {
        DrawTask task(tile, storage->options()->tileSize, key.rasterScale, drawRect);
        tileTasks->push_back(std::move(task));
      }
    }
  }
  for (auto& key : dirtyKeys) {
    storage->recycle(key);
  }
}

void TileInvalidator::RecycleCurrentTileTasks(TileStorage* storage,
                                              const std::vector<DrawTask>& tileTasks) {
  for (auto& task : tileTasks) {
    for (auto& tile : task.getTiles()) {
      storage->recycle({tile->tileX, tile->tileY, task.rasterScale()});
    }
  }
}

void TileInvalidator::RecycleBlankTiles(TileStorage* storage, const DrawTask& task,
                                        float zoomScale) {
  for (auto& tile : task.getTiles()) {
    TileKey key = {tile->tileX, tile->tileY, task.rasterScale()};
    if (!storage->recycle(key)) {
      continue;
    }
    // The slot stays valid for the rest of this frame: it is only rewritten when a later frame
    // takes it from the free list.
    storage->blankTileSet()->insert(key, zoomScale);
  }
}

}  // namespace tgfx
