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

#pragma once

#include <cstddef>
#include <memory>
#include <vector>
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class DrawTask;
class Layer;
class Surface;
struct CrossPassCache;
struct DisplayListRenderParams;

struct BackgroundFootprint {
  Rect rect = Rect::MakeEmpty();
  const Layer* layer = nullptr;
  float alpha = 1.0f;
  float scale = 1.0f;
};

enum class BackgroundCaptureResult {
  Empty,
  Failed,
  Captured,
};

/**
 * Collects background style footprints and captures the backdrops those styles sample.
 */
class BackgroundHelper {
 public:
  // Collects the visible background footprints touched by the frame tile tasks.
  static std::vector<BackgroundFootprint> CollectFrameFootprints(
      const DisplayListRenderParams& renderParams, const std::vector<DrawTask>& tileTasks);

  // Counts the visible background footprints intersecting a tile task.
  static size_t FootprintCountFor(const DrawTask& task,
                                  const std::vector<BackgroundFootprint>& footprints);

  // Counts the visible background footprints intersecting a zoom-space rect.
  static size_t FootprintCountForRect(const Rect& tileRect, const Matrix& inverseViewMatrix,
                                      float rasterScale,
                                      const std::vector<BackgroundFootprint>& footprints);

  // Captures the background styles sampled by the render rects; returns nullptr when nothing is
  // captured.
  static std::unique_ptr<CrossPassCache> Capture(const DisplayListRenderParams& renderParams,
                                                 Surface* surface,
                                                 const std::vector<Rect>& renderRects,
                                                 const Matrix& viewMatrix);

  // Captures a group of tile tasks sharing one raster scale and returns an empty snapshot map when
  // the group has no background style samples.
  static std::unique_ptr<CrossPassCache> CaptureTasks(const DisplayListRenderParams& renderParams,
                                                      Surface* surface,
                                                      const std::vector<DrawTask>& tileTasks,
                                                      const std::vector<size_t>& taskIndices,
                                                      float rasterScale);

  // Merges overlapping or touching rects in place to reduce the cull list size.
  static void MergeCullRects(std::vector<Rect>* rects);

  // Builds the cull rect list from footprints and captured rects, falling back to per-capture
  // bounds when the merged list is too large.
  static std::vector<Rect> BuildCullRects(const std::vector<Rect>& footprints,
                                          const std::vector<Rect>& captureRects);

  // Intersects each footprint with each captured rect, dropping footprints that overlap none.
  static std::vector<Rect> NarrowCullRects(const std::vector<Rect>& footprints,
                                           const std::vector<Rect>& captureRects);

 private:
  static bool HasVisibleOwnBackgroundStyle(const Layer* layer, float alpha, float scale);

  static std::vector<Rect> CollectFootprints(const DisplayListRenderParams& renderParams,
                                             const Rect& worldBounds);

  static BackgroundCaptureResult CaptureInto(const DisplayListRenderParams& renderParams,
                                             Surface* surface, const std::vector<Rect>& renderRects,
                                             const Matrix& viewMatrix, CrossPassCache* cache);

  static std::vector<Rect> ComputeCaptureCullRects(const DisplayListRenderParams& renderParams,
                                                   const std::vector<Rect>& worldRects,
                                                   const Matrix& pixelToWorld);

  static void CollectFootprintEntries(const DisplayListRenderParams& renderParams,
                                      const Rect& worldBounds,
                                      std::vector<BackgroundFootprint>* footprints);

  static void CollectBackgroundFootprintEntries(const Layer* layer, const Rect& bounds,
                                                bool clipped, bool covered,
                                                std::vector<BackgroundFootprint>* entries,
                                                float alpha, float scale);

  static bool HasVisibleBackgroundStyle(const Layer* layer, const Rect& unionRect,
                                        const std::vector<Rect>& rects, float scale);

  static std::vector<Rect> MakeStyleSourceRects(const DisplayListRenderParams& renderParams,
                                                const std::vector<Rect>& renderRects,
                                                const Matrix& viewMatrix);
};
}  // namespace tgfx
