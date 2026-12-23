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

#include <memory>
#include <utility>
#include <vector>
#include "layers/CrossPassCache.h"

namespace tgfx {
struct BackgroundFootprint;
class DrawTask;
struct DisplayListRenderParams;
class Surface;
class TileFrameBudget;

/**
 * Manages the background captures of one tiled frame, including required captures grouped by
 * raster scale and optional task groups captured on demand within the frame budget.
 */
class TileCaptureScheduler {
 public:
  TileCaptureScheduler(const DisplayListRenderParams& renderParams, Surface* surface,
                       const std::vector<DrawTask>& tileTasks, bool hasBackgroundStyle,
                       bool budgetEnabled);
  ~TileCaptureScheduler();

  // Returns the capture to use for a task at the given ordered position, capturing an optional
  // task group on demand.
  CrossPassCache* resolveCapture(const DrawTask& task, size_t orderIndex,
                                 const std::vector<size_t>& order, const TileFrameBudget& budget,
                                 const std::vector<BackgroundFootprint>& frameFootprints);

 private:
  static std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>> CaptureTasksByScale(
      const DisplayListRenderParams& renderParams, Surface* surface,
      const std::vector<DrawTask>& tileTasks, bool skipOptional);

  static std::unique_ptr<CrossPassCache> CaptureOptionalTaskGroup(
      const DisplayListRenderParams& renderParams, Surface* surface,
      const std::vector<DrawTask>& tileTasks, const std::vector<size_t>& order, size_t orderIndex,
      float rasterScale, const TileFrameBudget& budget,
      const std::vector<BackgroundFootprint>& frameFootprints, size_t* groupEndOut);

  CrossPassCache* findScaleCapture(float rasterScale) const;

  const DisplayListRenderParams& renderParams;
  Surface* surface = nullptr;
  const std::vector<DrawTask>& tileTasks;
  bool hasBackgroundStyle = false;
  std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>> scaleCaptures = {};
  struct OptionalCaptureGroup {
    std::unique_ptr<CrossPassCache> capture = nullptr;
    float rasterScale = 0.0f;
    size_t endIndex = 0;
  };
  OptionalCaptureGroup optionalGroup = {};
};
}  // namespace tgfx
