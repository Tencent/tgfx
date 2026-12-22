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
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/ZoomScaleUtils.h"
#include "layers/displaylist/render/DisplayListDirectRenderer.h"
#include "layers/displaylist/render/tile/DrawTask.h"
#include "layers/displaylist/render/tile/TileCaptureScheduler.h"
#include "layers/displaylist/render/tile/TileFallbackTree.h"
#include "layers/displaylist/render/tile/TileFrameBudget.h"
#include "layers/displaylist/render/tile/TileInvalidator.h"
#include "layers/displaylist/render/tile/TileTaskAssembler.h"
#include "layers/displaylist/render/tile/TileTaskUtils.h"
#include "tgfx/core/Surface.h"
#include "tgfx/layers/DisplayListTypes.h"

namespace tgfx {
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
  auto baseLevel = GetTileLevel(currentZoomScale());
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
        storage.pool()->find({tile->tileX, tile->tileY, entry.rasterScale}) != tile) {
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

std::vector<Rect> DisplayListTiledRenderer::onRender(Surface* surface, bool autoClear,
                                                     const std::vector<Rect>& dirtyRegions) {
  handleOptionChanges();
  if (!storage.atlases().empty() && !storage.matchesTarget(surface)) {
    resetCaches();
  }
  storage.updateCapacity(surface);
  if (lastZoomScaleInt != renderParams().zoomScaleInt) {
    storage.blankTileSet()->dropStaleScales(currentZoomScale());
  }
  auto zoomScale = currentZoomScale();
  const auto fallbackLevels = fallbackLevelCount();
  const auto dirtyRects = dirtyRegions.empty()
                              ? std::vector<Rect>{}
                              : MapDirtyRegions(dirtyRegions, Matrix::MakeScale(zoomScale), true);
  TileInvalidator invalidator(&storage, zoomScale, rootRenderBounds(), fallbackLevels);
  auto tileTasks = invalidator.invalidateTiles(
      dirtyRegions, dirtyRects, GetViewportRect(surface, renderParams().contentOffset));
  replayPendingTasks(surface, zoomScale, &tileTasks);
  const auto viewportChanged = lastContentOffset != renderParams().contentOffset ||
                               lastZoomScaleInt != renderParams().zoomScaleInt;
  const auto zoomingIn = renderParams().zoomScaleInt > lastZoomScaleInt;
  if (viewportChanged) {
    updateMousePosition();
    lastContentOffset = renderParams().contentOffset;
    lastZoomScaleInt = renderParams().zoomScaleInt;
  }
  needsMoreFrames = false;
  TileTaskAssembler assembler(&storage, renderParams(), rootRenderBounds(), zoomScale,
                              fallbackLevels, mousePosition, viewportChanged, zoomingIn);
  std::vector<Rect> skippedRects = {};
  auto screenTasks = assembler.collectScreenTasks(surface, dirtyRects, &tileTasks, &skippedRects,
                                                  &needsMoreFrames);
  // Skipped rects must keep the tiled path; only fall back when both are empty.
  if (screenTasks.empty() && skippedRects.empty()) {
    TileInvalidator::recycleCurrentTileTasks(&storage, tileTasks);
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
    scaleCaptures = TileCaptureScheduler::captureTasksByScale(renderParams(), surface, tileTasks,
                                                              budgetEnabled);
  }
  std::vector<std::pair<float, CrossPassCache*>> captureLookup = {};
  for (auto& scaleCapture : scaleCaptures) {
    captureLookup.push_back({scaleCapture.first, scaleCapture.second.get()});
  }
  std::vector<DrawTask> droppedTasks = {};
  auto drawnDirtyRects = drawTileTasks(tileTasks, surface, zoomScale, budget, captureLookup,
                                       &droppedTasks, hasBackground, frameFootprints);
  if (!droppedTasks.empty()) {
    TileInvalidator::recycleCurrentTileTasks(&storage, droppedTasks);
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
    screenTasks = assembler.assembleScreenTasks(surface, &skippedRects);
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
  // go from the coarsest tree level to the current-scale cells, so the base tiles come before the refinements and
  // the screen sharpens evenly. The sort is stable, so the cells keep their order by mouse distance.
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
          optionalCapture = TileCaptureScheduler::captureOptionalTaskGroup(
              renderParams(), surface, tileTasks, order, orderIndex, rasterScale, frameBudget,
              frameFootprints, &groupEnd);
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
      TileInvalidator::recycleBlankTiles(&storage, task, zoomScale);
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
    // A task reports its tileRect in its own raster cells. Scale it to the zoom cells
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

bool DisplayListTiledRenderer::drawTileTask(const DrawTask& task, CrossPassCache* crossPassCache,
                                            RenderBudget* renderBudget, bool* borrowedCache) const {
  auto* surface = storage.atlas(task.sourceIndex());
  DEBUG_ASSERT(surface != nullptr);
  auto canvas = surface->getCanvas();
  AutoCanvasRestore autoRestore(canvas);
  Matrix viewMatrix = Matrix::I();
  Rect clipRect = {};
  GetTileDrawGeometry(task, &viewMatrix, &clipRect);
  DrawRootLayerOptions options = {};
  options.crossPassCache = crossPassCache;
  options.storeStyleSources = true;
  options.renderBudget = renderBudget;
  options.borrowedCache = borrowedCache;
  return drawRootLayer(surface, clipRect, viewMatrix, options);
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

  const auto zoomScale = currentZoomScale();
  auto renderBounds = rootRenderBounds();
  renderBounds.scale(zoomScale, zoomScale);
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
      currentZoomScale() / ToZoomScaleFloat(lastZoomScaleInt, renderParams().zoomScalePrecision);
  DEBUG_ASSERT(scale != 1.0f);
  const auto invScaleFactor = 1.0f / (1.0f - scale);
  mousePosition = (renderParams().contentOffset - lastContentOffset * scale) * invScaleFactor;
  mousePosition -= renderParams().contentOffset;
}
}  // namespace tgfx
