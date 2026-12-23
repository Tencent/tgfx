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
#include <utility>
#include <vector>
#include "layers/CrossPassCache.h"
#include "layers/TilePool.h"
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/ZoomScaleUtils.h"
#include "layers/displaylist/render/BackgroundHelper.h"
#include "layers/displaylist/render/DisplayListDirectRenderer.h"
#include "layers/displaylist/render/tile/DrawTask.h"
#include "layers/displaylist/render/tile/TileCaptureScheduler.h"
#include "layers/displaylist/render/tile/TileInvalidator.h"
#include "layers/displaylist/render/tile/TileTaskAssembler.h"
#include "tgfx/core/Surface.h"

namespace tgfx {
DisplayListTiledRenderer::DisplayListTiledRenderer(const TileRenderOptions* options)
    : storage(options), drawExecutor(this, &storage) {
  DEBUG_ASSERT(options != nullptr);
}

void DisplayListTiledRenderer::resetCaches() {
  storage.clear();
  drawExecutor.reset();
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
  return needsMoreFrames || drawExecutor.hasPendingReplayTasks();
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
  drawExecutor.replayPendingTasks(surface, zoomScale, &tileTasks);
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
  TileFrameBudget budget(storage.options()->tileTimeBudget, drawExecutor.budgetState());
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
  auto drawnDirtyRects =
      drawExecutor.drawTileTasks(tileTasks, surface, zoomScale, budget, captureLookup,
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
  drawExecutor.drawScreenTasks(std::move(screenTasks), std::move(skippedRects), surface, autoClear);
  return drawnDirtyRects;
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
