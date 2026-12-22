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

#include "layers/displaylist/BackgroundHelper.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "layers/BackgroundHandler.h"
#include "layers/BackgroundSnapshotMap.h"
#include "layers/BackgroundSource.h"
#include "layers/CaptureCulling.h"
#include "layers/CrossPassCache.h"
#include "layers/DrawArgs.h"
#include "layers/RootLayer.h"
#include "layers/displaylist/DisplayListRenderer.h"
#include "layers/displaylist/DisplayListUtils.h"
#include "layers/displaylist/DrawTask.h"
#include "layers/displaylist/TileFrameBudget.h"
#include "tgfx/gpu/Context.h"

namespace tgfx {
static constexpr size_t MAX_CULL_RECTS = 32;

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

static bool captureCullingEnabledForTests = true;

bool CaptureCullingEnabledForTests() {
  return captureCullingEnabledForTests;
}

void SetCaptureCullingEnabledForTests(bool enabled) {
  captureCullingEnabledForTests = enabled;
}

std::unique_ptr<CrossPassCache> BackgroundHelper::CaptureTasks(
    const DisplayListRenderParams& renderParams, Surface* surface,
    const std::vector<DrawTask>& tileTasks, const std::vector<size_t>& taskIndices,
    float rasterScale) {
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
  auto status = CaptureInto(renderParams, surface, taskRects, viewMatrix, cache.get());
  if (status == BackgroundCaptureResult::Failed) {
    return nullptr;
  }
  if (status == BackgroundCaptureResult::Empty) {
    // No background style samples inside this group, so there is nothing to capture. The layer style
    // sources are still shared: the first task records each one and the others reuse it.
    CrossPassCache::ScaleCapture capture = {};
    capture.rasterScale = rasterScale;
    capture.snapshots = std::make_unique<BackgroundSnapshotMap>();
    capture.snapshots->styleSourceRects = MakeStyleSourceRects(renderParams, taskRects, viewMatrix);
    capture.snapshots->styleSourceScale = rasterScale;
    cache->appendCapture(std::move(capture));
  }
  return cache;
}

std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>>
BackgroundHelper::CaptureTasksByScale(const DisplayListRenderParams& renderParams, Surface* surface,
                                      const std::vector<DrawTask>& tileTasks, bool skipOptional) {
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
    auto cache = CaptureTasks(renderParams, surface, tileTasks, group.second, group.first);
    captures.push_back({group.first, std::move(cache)});
  }
  return captures;
}

std::unique_ptr<CrossPassCache> BackgroundHelper::CaptureOptionalTaskGroup(
    const DisplayListRenderParams& renderParams, Surface* surface,
    const std::vector<DrawTask>& tileTasks, const std::vector<size_t>& order, size_t orderIndex,
    float rasterScale, const TileFrameBudget& budget,
    const std::vector<BackgroundFootprint>& frameFootprints, size_t* groupEndOut) {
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
      estimateUs = budget.captureCostUs(
          FootprintCountForRect(candidateRect, inverseViewMatrix, rasterScale, frameFootprints));
    }
    if (estimateUs > budgetLeftUs) {
      break;
    }
    groupRect = candidateRect;
    groupIndices.push_back(nextIndex);
    ++groupEnd;
  }
  *groupEndOut = groupEnd;
  return CaptureTasks(renderParams, surface, tileTasks, groupIndices, rasterScale);
}

size_t BackgroundHelper::FootprintCountFor(
    const DrawTask& task, const std::vector<BackgroundFootprint>& frameFootprints) {
  auto rasterScale = task.rasterScale();
  if (frameFootprints.empty() || FloatNearlyZero(rasterScale)) {
    return 0;
  }
  auto viewMatrix = Matrix::MakeScale(rasterScale);
  Matrix inverse = Matrix::I();
  if (!viewMatrix.invert(&inverse)) {
    return 0;
  }
  return FootprintCountForRect(task.tileRect(), inverse, rasterScale, frameFootprints);
}

size_t BackgroundHelper::FootprintCountForRect(const Rect& tileRect,
                                               const Matrix& inverseViewMatrix, float rasterScale,
                                               const std::vector<BackgroundFootprint>& footprints) {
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

// Merges the rects that overlap or touch, so many styles sitting next to each other do not multiply
// the per-layer cull loop. Every join restarts the scan and a scan is O(n^2), so the loop is O(n^3)
// in the worst case: the callers size the list before calling.
void BackgroundHelper::MergeCullRects(std::vector<Rect>* rects) {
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
std::vector<Rect> BackgroundHelper::BuildCullRects(const std::vector<Rect>& footprints,
                                                   const std::vector<Rect>& captureRects) {
  auto narrowed = NarrowCullRects(footprints, captureRects);
  if (narrowed.empty()) {
    return {};
  }
  if (narrowed.size() <= 4 * MAX_CULL_RECTS) {
    MergeCullRects(&narrowed);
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
std::vector<Rect> BackgroundHelper::ComputeCaptureCullRects(
    const DisplayListRenderParams& renderParams, const std::vector<Rect>& worldRects,
    const Matrix& pixelToWorld) {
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
  auto footprints = CollectFootprints(renderParams, captureBounds);
  if (footprints.empty()) {
    return {};
  }
  for (auto& footprint : footprints) {
    footprint = RoundOutToCapturedPixels(footprint, worldToPixel, pixelToWorld);
  }
  return BuildCullRects(footprints, worldRects);
}

// Intersects each footprint with each captured rect instead of with their union, so the narrowed
// cull never covers more than the capture would have drawn without the footprints. Footprints that
// overlap no captured rect are dropped.
std::vector<Rect> BackgroundHelper::NarrowCullRects(const std::vector<Rect>& footprints,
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
bool BackgroundHelper::HasVisibleOwnBackgroundStyle(const Layer* layer, float alpha, float scale) {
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

void BackgroundHelper::CollectBackgroundFootprintEntries(const Layer* layer, const Rect& bounds,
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
    CollectBackgroundFootprintEntries(child.get(), bounds, clipped, covered, entries,
                                      alpha * child->_alpha, childScale);
  }
}

std::vector<BackgroundFootprint> BackgroundHelper::CollectFrameFootprints(
    const DisplayListRenderParams& renderParams, const std::vector<DrawTask>& tileTasks) {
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
  worldBounds.outset(renderParams.root->maxBackgroundOutset,
                     renderParams.root->maxBackgroundOutset);
  std::vector<BackgroundFootprint> entries = {};
  CollectFootprintEntries(renderParams, worldBounds, &entries);
  return entries;
}

void BackgroundHelper::CollectFootprintEntries(const DisplayListRenderParams& renderParams,
                                               const Rect& worldBounds,
                                               std::vector<BackgroundFootprint>* footprints) {
  CollectBackgroundFootprintEntries(renderParams.root, worldBounds, false, false, footprints, 1.0f,
                                    1.0f);
}

std::vector<Rect> BackgroundHelper::CollectFootprints(const DisplayListRenderParams& renderParams,
                                                      const Rect& worldBounds) {
  std::vector<BackgroundFootprint> entries = {};
  CollectFootprintEntries(renderParams, worldBounds, &entries);
  std::vector<Rect> footprints = {};
  footprints.reserve(entries.size());
  for (const auto& entry : entries) {
    footprints.push_back(entry.rect);
  }
  return footprints;
}

bool BackgroundHelper::HasVisibleBackgroundStyle(const Layer* layer, const Rect& unionRect,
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

std::vector<Rect> BackgroundHelper::MakeStyleSourceRects(
    const DisplayListRenderParams& renderParams, const std::vector<Rect>& renderRects,
    const Matrix& viewMatrix) {
  std::vector<Rect> worldRects = {};
  if (!MapRenderRectsToWorld(renderRects, viewMatrix, &worldRects)) {
    return {};
  }
  for (auto& worldRect : worldRects) {
    worldRect.outset(renderParams.root->maxBackgroundOutset,
                     renderParams.root->maxBackgroundOutset);
  }
  return worldRects;
}

std::unique_ptr<CrossPassCache> BackgroundHelper::Capture(
    const DisplayListRenderParams& renderParams, Surface* surface,
    const std::vector<Rect>& renderRects, const Matrix& viewMatrix) {
  auto crossPassCache = std::make_unique<CrossPassCache>();
  if (CaptureInto(renderParams, surface, renderRects, viewMatrix, crossPassCache.get()) !=
      BackgroundCaptureResult::Captured) {
    return nullptr;
  }
  return crossPassCache;
}

BackgroundCaptureResult BackgroundHelper::CaptureInto(const DisplayListRenderParams& renderParams,
                                                      Surface* surface,
                                                      const std::vector<Rect>& renderRects,
                                                      const Matrix& viewMatrix,
                                                      CrossPassCache* cache) {
  DEBUG_ASSERT(surface != nullptr);
  DEBUG_ASSERT(cache != nullptr);
  if (!renderParams.root->hasBackgroundStyle(1.0f)) {
    return BackgroundCaptureResult::Empty;
  }
  if (renderRects.empty()) {
    return BackgroundCaptureResult::Empty;
  }
  auto context = surface->getContext();
  if (context == nullptr) {
    return BackgroundCaptureResult::Failed;
  }
  // createBackgroundSource takes a surface-pixel-space rect for sizing; BackgroundCapturer::Run
  // takes world-space renderRects (pre-outset by blur sampling range) for per-rect culling.
  Rect surfaceUnion = Rect::MakeEmpty();
  std::vector<Rect> worldRects = {};
  if (!MapRenderRectsToWorld(renderRects, viewMatrix, &worldRects, &surfaceUnion)) {
    return BackgroundCaptureResult::Failed;
  }
  if (worldRects.empty()) {
    return BackgroundCaptureResult::Empty;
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
  if (!HasVisibleBackgroundStyle(renderParams.root, unionRect, worldRects, deviceScale)) {
    return BackgroundCaptureResult::Empty;
  }
  // Expand by the max blur outset so layers whose bounds sit just outside the dirty rects but
  // still contribute pixels to the blur sampling region are not culled by the capture pass.
  for (auto& rect : worldRects) {
    rect.outset(renderParams.root->maxBackgroundOutset, renderParams.root->maxBackgroundOutset);
  }
  CrossPassCache::ScaleCapture capture = {};
  capture.rasterScale = viewMatrix.getMaxScale();
  DrawArgs args(context);
  args.dstColorSpace = surface->colorSpace();
  args.subtreeCacheMaxSize = renderParams.subtreeCacheMaxSize;
  args.fragmentSequences = &capture.fragmentSequences;
  auto bgSource = renderParams.root->createBackgroundSource(context, surfaceUnion, viewMatrix,
                                                            false, args.dstColorSpace);
  if (bgSource == nullptr) {
    return BackgroundCaptureResult::Failed;
  }
  // The layers to draw can be narrowed to the area the background styles sample, while the surface
  // still covers every render rect: keeping the captured area unchanged keeps the multi-pass
  // structure (and the style output sharing that depends on it) intact.
  auto culledRects =
      ComputeCaptureCullRects(renderParams, worldRects, bgSource->backgroundMatrix());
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
  if (renderParams.backgroundColor != Color::Transparent()) {
    bgSource->getCanvas()->drawColor(renderParams.backgroundColor, BlendMode::SrcOver);
  }
  // The cached layer style sources are reused by every pass drawing with this map.
  snapshotMap->styleSourceRects = worldRects;
  snapshotMap->styleSourceScale = capture.rasterScale;
  BackgroundCapturer::Run(renderParams.root, args, std::move(bgSource), snapshotMap.get(),
                          cullWorldRects, snapshotMap->styleSourceRects, 1.0f);
  capture.snapshots = std::move(snapshotMap);
  cache->appendCapture(std::move(capture));
  return BackgroundCaptureResult::Captured;
}
}  // namespace tgfx
