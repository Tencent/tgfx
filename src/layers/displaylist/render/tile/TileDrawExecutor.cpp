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

#include "layers/displaylist/render/tile/TileDrawExecutor.h"
#include <algorithm>
#include <memory>
#include <utility>
#include <vector>
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "layers/CrossPassCache.h"
#include "layers/DrawArgs.h"
#include "layers/TilePool.h"
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/render/BackgroundHelper.h"
#include "layers/displaylist/render/DisplayListRenderer.h"
#include "layers/displaylist/render/tile/DrawTask.h"
#include "layers/displaylist/render/tile/TileCaptureScheduler.h"
#include "layers/displaylist/render/tile/TileInvalidator.h"
#include "layers/displaylist/render/tile/TileStorage.h"
#include "layers/displaylist/render/tile/TileTaskUtils.h"
#include "tgfx/core/Surface.h"

namespace tgfx {
static std::vector<size_t> OrderTileTasks(const std::vector<DrawTask>& tileTasks) {
  std::vector<size_t> order = {};
  order.reserve(tileTasks.size());
  std::vector<size_t> optionalOrder = {};
  for (size_t i = 0; i < tileTasks.size(); ++i) {
    (tileTasks[i].optional() ? optionalOrder : order).push_back(i);
  }
  SortOptionalTasksByTreeLevel(&optionalOrder, tileTasks);
  order.insert(order.end(), optionalOrder.begin(), optionalOrder.end());
  return order;
}

static CrossPassCache* FindScaleCapture(
    const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures, float rasterScale) {
  for (auto& scaleCapture : scaleCaptures) {
    if (scaleCapture.first == rasterScale) {
      return scaleCapture.second;
    }
  }
  return nullptr;
}

static Rect ScaleTaskDirtyRect(const DrawTask& task, float zoomScale, const Point& contentOffset) {
  // A task reports its tileRect in its own raster cells. Scale it to the zoom cells first, then
  // shift it by the content offset to reach surface pixels.
  auto dirtyRect = task.tileRect();
  auto displayScale = zoomScale / task.rasterScale();
  if (displayScale != 1.0f) {
    dirtyRect.scale(displayScale, displayScale);
  }
  dirtyRect.offset(contentOffset.x, contentOffset.y);
  return dirtyRect;
}

TileDrawExecutor::TileDrawExecutor(const DisplayListRenderer* renderer, TileStorage* storage)
    : renderer(renderer), storage(storage) {
  DEBUG_ASSERT(renderer != nullptr);
  DEBUG_ASSERT(storage != nullptr);
}

void TileDrawExecutor::reset() {
  pendingReplayTasks.clear();
  budgetState = {};
}

void TileDrawExecutor::replayPendingTasks(const Surface* surface, float zoomScale,
                                          std::vector<DrawTask>* tileTasks) {
  if (pendingReplayTasks.empty()) {
    return;
  }
  auto pending = std::move(pendingReplayTasks);
  pendingReplayTasks.clear();
  auto pendingRect = GetViewportRect(surface, renderer->renderParams().contentOffset);
  pendingRect = GetVisibleContentRect(pendingRect, renderer->rootRenderBounds(), zoomScale);
  for (auto& entry : pending) {
    auto tile = entry.tile;
    if (tile == nullptr ||
        storage->pool()->find({tile->tileX, tile->tileY, entry.rasterScale}) != tile) {
      continue;
    }
    auto visible = false;
    if (!pendingRect.isEmpty() && zoomScale > 0.0f) {
      auto scaledRect = pendingRect;
      auto ratio = entry.rasterScale / zoomScale;
      scaledRect.scale(ratio, ratio);
      scaledRect.roundOut();
      visible = Rect::Intersects(tile->getTileRect(storage->options()->tileSize), scaledRect);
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
        storage->recycle({tile->tileX, tile->tileY, entry.rasterScale});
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
    tileTasks->emplace_back(tile, storage->options()->tileSize, entry.rasterScale);
  }
}

std::vector<Rect> TileDrawExecutor::drawTileTasks(
    const std::vector<DrawTask>& tileTasks, Surface* surface, float zoomScale,
    const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures,
    std::vector<DrawTask>* droppedTasks, bool hasBackgroundStyle,
    const std::vector<BackgroundFootprint>& frameFootprints) {
  std::vector<Rect> dirtyRects = {};
  auto surfaceRect = Rect::MakeWH(surface->width(), surface->height());
  TileFrameBudget frameBudget(storage->options()->tileTimeBudget, &budgetState);
  const bool budgetEnabled = frameBudget.enabled();
  RenderBudget renderBudget = {};
  bool borrowedCache = false;
  // Tasks that are always drawn go first, so optional ones never starve them. The optional tasks
  // go from the coarsest tree level to the current-scale cells, so the base tiles come before the
  // refinements and the screen sharpens evenly. The sort is stable, so the cells keep their order
  // by mouse distance.
  auto order = OrderTileTasks(tileTasks);
  std::unique_ptr<CrossPassCache> optionalCapture = nullptr;
  float optionalCaptureScale = 0.0f;
  size_t optionalCaptureEnd = 0;
  for (size_t orderIndex = 0; orderIndex < order.size(); ++orderIndex) {
    auto taskIndex = order[orderIndex];
    const auto& task = tileTasks[taskIndex];
    auto rasterScale = task.rasterScale();
    size_t footprints = 0;
    if (task.optional() && budgetEnabled && hasBackgroundStyle && !FloatNearlyZero(rasterScale) &&
        frameBudget.needsFootprintCount(task)) {
      footprints = BackgroundHelper::FootprintCountFor(task, frameFootprints);
    }
    if (!frameBudget.admitTask(task, footprints)) {
      droppedTasks->push_back(task);
      continue;
    }
    const auto startElapsed = task.isBase() ? frameBudget.elapsedUs() : 0.0;
    auto capture = resolveTaskCapture(task, surface, orderIndex, budgetEnabled, hasBackgroundStyle,
                                      tileTasks, order, scaleCaptures, frameBudget, frameFootprints,
                                      &optionalCapture, &optionalCaptureScale, &optionalCaptureEnd);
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
      TileInvalidator::recycleBlankTiles(storage, task, zoomScale);
    } else {
      for (const auto& tile : task.getTiles()) {
        tile->drawn = true;
        if (borrowed) {
          queueReplayTask(tile, rasterScale);
        }
      }
    }
    auto dirtyRect = ScaleTaskDirtyRect(task, zoomScale, renderer->renderParams().contentOffset);
    if (dirtyRect.intersect(surfaceRect)) {
      dirtyRects.emplace_back(dirtyRect);
    }
  }
  frameBudget.finishFrame();
  return dirtyRects;
}

CrossPassCache* TileDrawExecutor::resolveTaskCapture(
    const DrawTask& task, Surface* surface, size_t orderIndex, bool budgetEnabled,
    bool hasBackgroundStyle, const std::vector<DrawTask>& tileTasks,
    const std::vector<size_t>& order,
    const std::vector<std::pair<float, CrossPassCache*>>& scaleCaptures,
    TileFrameBudget& frameBudget, const std::vector<BackgroundFootprint>& frameFootprints,
    std::unique_ptr<CrossPassCache>* optionalCapture, float* optionalCaptureScale,
    size_t* optionalCaptureEnd) const {
  auto rasterScale = task.rasterScale();
  if (task.optional() && budgetEnabled) {
    if (!hasBackgroundStyle || FloatNearlyZero(rasterScale)) {
      return nullptr;
    }
    // Capture only after the budget admits the first task of a run. Consecutive optional tasks of
    // one scale share one capture, adding tiles while the union's estimated capture cost fits the
    // remaining budget so a tight budget does not pay for dropped tiles.
    const bool reusable = *optionalCapture != nullptr && *optionalCaptureScale == rasterScale &&
                          orderIndex < *optionalCaptureEnd;
    if (!reusable) {
      size_t groupEnd = orderIndex;
      *optionalCapture = TileCaptureScheduler::captureOptionalTaskGroup(
          renderer->renderParams(), surface, tileTasks, order, orderIndex, rasterScale, frameBudget,
          frameFootprints, &groupEnd);
      *optionalCaptureScale = rasterScale;
      *optionalCaptureEnd = groupEnd;
    }
    return optionalCapture->get();
  }
  return FindScaleCapture(scaleCaptures, rasterScale);
}

void TileDrawExecutor::queueReplayTask(const std::shared_ptr<Tile>& tile, float rasterScale) {
  for (auto& pending : pendingReplayTasks) {
    if (pending.tile == tile) {
      return;
    }
  }
  pendingReplayTasks.push_back({tile, rasterScale});
}

bool TileDrawExecutor::drawTileTask(const DrawTask& task, CrossPassCache* crossPassCache,
                                    RenderBudget* renderBudget, bool* borrowedCache) const {
  auto* atlas = storage->atlas(task.sourceIndex());
  DEBUG_ASSERT(atlas != nullptr);
  auto canvas = atlas->getCanvas();
  AutoCanvasRestore autoRestore(canvas);
  Matrix viewMatrix = Matrix::I();
  Rect clipRect = {};
  GetTileDrawGeometry(task, &viewMatrix, &clipRect);
  DrawRootLayerOptions options = {};
  options.crossPassCache = crossPassCache;
  options.storeStyleSources = true;
  options.renderBudget = renderBudget;
  options.borrowedCache = borrowedCache;
  return renderer->drawRootLayer(atlas, clipRect, viewMatrix, options);
}

void TileDrawExecutor::drawScreenTasks(std::vector<DrawTask> screenTasks,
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
  const auto& params = renderer->renderParams();
  canvas->setMatrix(Matrix::MakeTrans(params.contentOffset.x, params.contentOffset.y));
  Rect tileRect = {};
  for (auto& task : screenTasks) {
    const auto& atlasSurface = storage->atlas(task.sourceIndex());
    DEBUG_ASSERT(atlasSurface != nullptr);
    for (auto& tile : task.getTiles()) {
      if (!tile->rasterized) {
        LOGE(
            "TileDrawExecutor::drawScreenTasks() Tile (%d, %d) at scale %g of atlas %zu was never "
            "rasterized.",
            tile->tileX, tile->tileY, task.rasterScale(), tile->sourceIndex);
        DEBUG_ASSERT(false);
      }
    }
    auto image = atlasSurface->makeImageSnapshot();
    if (image == nullptr) {
      LOGE(
          "TileDrawExecutor::drawScreenTasks() Atlas %zu has no snapshot, so the tile at (%d, %d) "
          "is left unpainted.",
          task.sourceIndex(), task.getTiles().front()->tileX, task.getTiles().front()->tileY);
    }
    auto& sampling = task.identityScale() ? nearestSampling : linearSampling;
    canvas->drawImageRect(image, task.sourceRect(), task.tileRect(), sampling, &paint,
                          SrcRectConstraint::Strict, &task.strictRect());
    tileRect.join(task.tileRect());
  }

  auto screenRect = Rect::MakeWH(surface->width(), surface->height());
  screenRect.offset(-params.contentOffset.x, -params.contentOffset.y);

  paint.setColor(params.backgroundColor);
  for (auto& rect : skippedRects) {
    canvas->drawRect(rect, paint);
    tileRect.join(rect);
  }

  if (tileRect.contains(screenRect)) {
    return;
  }

  const auto zoomScale = renderer->currentZoomScale();
  auto renderBounds = renderer->rootRenderBounds();
  renderBounds.scale(zoomScale, zoomScale);
  renderBounds.roundOut();
  // Clip to render bounds because fallback tiles may extend beyond content due to roundOut.
  tileRect.intersect(renderBounds);

  paint.setColor(params.backgroundColor);
  auto backgroundRect = GetNonIntersectingRects(screenRect, tileRect);
  for (auto& rect : backgroundRect) {
    canvas->drawRect(rect, paint);
  }
}
}  // namespace tgfx
