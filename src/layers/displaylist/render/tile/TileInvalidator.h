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

#include <vector>
#include "tgfx/core/Rect.h"

namespace tgfx {
class DrawTask;
class TileStorage;

class TileInvalidator {
 public:
  TileInvalidator(TileStorage* storage, float zoomScale, const Rect& renderBounds,
                  int fallbackLevels);

  // Produces patch tasks for the dirty regions and invalidates cached tiles and blank marks.
  std::vector<DrawTask> invalidateTiles(const std::vector<Rect>& dirtyRegions,
                                        const std::vector<Rect>& dirtyRects,
                                        const Rect& viewportRect);

  // Recycles all tiles referenced by the given tasks.
  static void RecycleCurrentTileTasks(TileStorage* storage, const std::vector<DrawTask>& tileTasks);

  // Recycles the tiles of a blank task and records their keys as blank marks.
  static void RecycleBlankTiles(TileStorage* storage, const DrawTask& task, float zoomScale);

 private:
  void invalidateBlankTiles(const std::vector<Rect>& dirtyRegions);

  void invalidateCachedTiles(const std::vector<Rect>& dirtyRegions,
                             const std::vector<Rect>& dirtyRects, const Rect& viewportRect,
                             std::vector<DrawTask>* tileTasks);

  void patchCachedTiles(const std::vector<Rect>& dirtyRects, const Rect& viewportRect,
                        std::vector<DrawTask>* tileTasks);

  void promotePendingTiles(const std::vector<Rect>& dirtyRects, const Rect& viewportRect,
                           std::vector<DrawTask>* tileTasks);

  void invalidateOtherScaleTiles(const std::vector<Rect>& dirtyRegions, const Rect& viewportRect,
                                 std::vector<DrawTask>* tileTasks);

  TileStorage* storage = nullptr;
  float zoomScale = 1.0f;
  Rect renderBounds = {};
  int fallbackLevels = 0;
};
}  // namespace tgfx
