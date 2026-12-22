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

namespace tgfx {
struct CrossPassCache;
class DrawTask;
struct DisplayListRenderParams;
struct BackgroundFootprint;
class Surface;
class TileFrameBudget;

class TileCaptureScheduler {
 public:
  static std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>> captureTasksByScale(
      const DisplayListRenderParams& renderParams, Surface* surface,
      const std::vector<DrawTask>& tileTasks, bool skipOptional);

  static std::unique_ptr<CrossPassCache> captureOptionalTaskGroup(
      const DisplayListRenderParams& renderParams, Surface* surface,
      const std::vector<DrawTask>& tileTasks, const std::vector<size_t>& order, size_t orderIndex,
      float rasterScale, const TileFrameBudget& budget,
      const std::vector<BackgroundFootprint>& frameFootprints, size_t* groupEndOut);
};
}  // namespace tgfx
