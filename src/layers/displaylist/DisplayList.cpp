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

#include "tgfx/layers/DisplayList.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>
#include "layers/CrossPassCache.h"
#include "layers/RootLayer.h"
#include "layers/TilePool.h"
#include "layers/displaylist/DisplayListUtils.h"
#include "layers/displaylist/render/BackgroundHelper.h"
#include "layers/displaylist/render/DisplayListDirectRenderer.h"
#include "layers/displaylist/render/DisplayListPartialRenderer.h"
#include "layers/displaylist/render/DisplayListRenderer.h"
#include "layers/displaylist/render/DisplayListTiledRenderer.h"
#include "layers/displaylist/render/tile/TileStorage.h"

namespace tgfx {
static std::unique_ptr<DisplayListRenderer> CreateRenderer(RenderMode mode,
                                                           const TileRenderOptions* tileOptions) {
  switch (mode) {
    case RenderMode::Direct:
      return std::make_unique<DisplayListDirectRenderer>();
    case RenderMode::Partial:
      return std::make_unique<DisplayListPartialRenderer>();
    case RenderMode::Tiled:
      return std::make_unique<DisplayListTiledRenderer>(tileOptions);
  }
  DEBUG_ASSERT(false);
  return std::make_unique<DisplayListPartialRenderer>();
}

DisplayList::DisplayList() : _root(RootLayer::Make()) {
  _root->_root = _root.get();
  tileOptions = std::make_unique<TileRenderOptions>();
  renderer = CreateRenderer(RenderMode::Partial, tileOptions.get());
}

DisplayList::~DisplayList() {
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
  tileOptions->minFallbackScaleInt =
      ChangeZoomScalePrecision(tileOptions->minFallbackScaleInt, oldPrecision, precision);
  _hasContentChanged = true;
}

float DisplayList::minFallbackScale() const {
  return ToZoomScaleFloat(tileOptions->minFallbackScaleInt, _zoomScalePrecision);
}

int DisplayList::tileSize() const {
  return tileOptions->tileSize;
}

int DisplayList::maxTileCount() const {
  return tileOptions->maxTileCount;
}

TileUpdateMode DisplayList::tileUpdateMode() const {
  return tileOptions->tileUpdateMode;
}

int DisplayList::maxTilesRefinedPerFrame() const {
  return tileOptions->maxTilesRefinedPerFrame;
}

float DisplayList::tileTimeBudget() const {
  return tileOptions->tileTimeBudget;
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
  if (tileOptions->minFallbackScaleInt == value) {
    return;
  }
  tileOptions->minFallbackScaleInt = value;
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

RenderMode DisplayList::renderMode() const {
  return renderer->renderMode();
}

void DisplayList::setRenderMode(RenderMode renderMode) {
  if (renderer->renderMode() == renderMode) {
    return;
  }
  auto previous = std::move(renderer);
  renderer = CreateRenderer(renderMode, tileOptions.get());
  if (previous != nullptr) {
    renderer->inheritViewportState(*previous);
  }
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
  if (tileOptions->tileSize == tileSize) {
    return;
  }
  tileOptions->tileSize = tileSize;
}

void DisplayList::setMaxTileCount(int count) {
  if (count < 0) {
    count = 0;
  }
  if (tileOptions->maxTileCount == count) {
    return;
  }
  const auto previousCount = tileOptions->maxTileCount;
  tileOptions->maxTileCount = count;
  if (renderer != nullptr && renderer->renderMode() == RenderMode::Tiled && count > 0 &&
      (previousCount == 0 || count < previousCount) &&
      static_cast<DisplayListTiledRenderer*>(renderer.get())->hasCachedContent()) {
    _hasContentChanged = true;
  }
}

void DisplayList::setTileUpdateMode(TileUpdateMode mode) {
  if (tileOptions->tileUpdateMode == mode) {
    return;
  }
  tileOptions->tileUpdateMode = mode;
}

void DisplayList::setMaxTilesRefinedPerFrame(int count) {
  if (tileOptions->maxTilesRefinedPerFrame == count) {
    return;
  }
  tileOptions->maxTilesRefinedPerFrame = count;
}

void DisplayList::setTileTimeBudget(float microseconds) {
  auto budget = microseconds > 0.0f ? microseconds : 0.0f;
  if (tileOptions->tileTimeBudget == budget) {
    return;
  }
  tileOptions->tileTimeBudget = budget;
  _hasContentChanged = true;
}

void DisplayList::setBackgroundColor(const Color& color) {
  if (_backgroundColor == color) {
    return;
  }
  _backgroundColor = color;
  _root->invalidateContent();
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
  const bool hasRendererWork =
      _zoomScaleInt != 0 && renderer != nullptr && renderer->hasPendingWork();
  if (_hasContentChanged || hasRendererWork || _root->bitFields.dirtyDescendents) {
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

DisplayListRenderParams DisplayList::makeDisplayListRenderParams() const {
  DisplayListRenderParams context = {};
  context.root = _root.get();
  context.backgroundColor = _backgroundColor;
  context.zoomScaleInt = _zoomScaleInt;
  context.zoomScalePrecision = _zoomScalePrecision;
  context.contentOffset = _contentOffset;
  context.subtreeCacheMaxSize = _subtreeCacheMaxSize;
  return context;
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
  auto renderParams = makeDisplayListRenderParams();
  dirtyRegions = renderer->render(renderParams, surface, autoClear, dirtyRegions);
  if (_showDirtyRegions) {
    renderDirtyRegions(surface->getCanvas(), std::move(dirtyRegions));
  }
  _root->updateStaticSubtreeFlags();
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
  auto viewMatrix = Matrix::MakeScale(zoomScale());
  viewMatrix.postTranslate(_contentOffset.x, _contentOffset.y);
  return viewMatrix;
}

int DisplayList::maxTreeLevel() const {
  return ComputeMaxTreeLevel(tileOptions->minFallbackScaleInt, _zoomScalePrecision);
}

int DisplayList::fallbackLevelCount() const {
  auto baseLevel = GetTileLevel(ToZoomScaleFloat(_zoomScaleInt, _zoomScalePrecision));
  auto maxLevel = maxTreeLevel();
  int tiledTreeLevelCount = 0;
  if (renderer != nullptr && renderer->renderMode() == RenderMode::Tiled) {
    tiledTreeLevelCount =
        static_cast<const DisplayListTiledRenderer*>(renderer.get())->treeLevelCount();
  }
  if (maxLevel >= baseLevel + tiledTreeLevelCount) {
    return tiledTreeLevelCount;
  }
  return std::max(maxLevel - baseLevel + 1, 0);
}

bool DisplayList::drawRootLayer(Surface* surface, const Rect& drawRect, const Matrix& viewMatrix,
                                bool autoClear, CrossPassCache* crossPassCache,
                                bool storeStyleSources, RenderBudget* renderBudget,
                                bool* borrowedCache) const {
  return renderer != nullptr &&
         renderer->drawRootLayer(makeDisplayListRenderParams(), surface, drawRect, viewMatrix,
                                 autoClear, crossPassCache, storeStyleSources, renderBudget,
                                 borrowedCache);
}

std::vector<Rect> DisplayList::collectBackgroundFootprints(const Rect& worldBounds) const {
  return BackgroundHelper::CollectFootprints(makeDisplayListRenderParams(), worldBounds);
}

std::vector<Rect> DisplayList::computeCaptureCullRects(const std::vector<Rect>& worldRects,
                                                       const Matrix& pixelToWorld) const {
  return BackgroundHelper::ComputeCaptureCullRects(makeDisplayListRenderParams(), worldRects,
                                                   pixelToWorld);
}

std::unique_ptr<CrossPassCache> DisplayList::captureBackgrounds(
    Surface* surface, const std::vector<Rect>& renderRects, const Matrix& viewMatrix) const {
  return BackgroundHelper::Capture(makeDisplayListRenderParams(), surface, renderRects, viewMatrix);
}

DisplayList::BackgroundCaptureStatus DisplayList::captureBackgroundsInto(
    Surface* surface, const std::vector<Rect>& renderRects, const Matrix& viewMatrix,
    CrossPassCache* cache) const {
  auto result = BackgroundHelper::CaptureInto(makeDisplayListRenderParams(), surface, renderRects,
                                              viewMatrix, cache);
  switch (result) {
    case BackgroundCaptureResult::Empty:
      return BackgroundCaptureStatus::Empty;
    case BackgroundCaptureResult::Failed:
      return BackgroundCaptureStatus::Failed;
    case BackgroundCaptureResult::Captured:
      return BackgroundCaptureStatus::Captured;
  }
  return BackgroundCaptureStatus::Failed;
}
}  // namespace tgfx
