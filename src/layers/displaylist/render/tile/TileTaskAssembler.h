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
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class DrawTask;
class Tile;
struct DisplayListRenderParams;
class Surface;
class TileStorage;
struct TileRange;

class TileTaskAssembler {
 public:
  TileTaskAssembler(TileStorage* storage, const DisplayListRenderParams& params,
                    const Rect& renderBounds, float zoomScale, int fallbackLevels,
                    const Point& mousePosition, bool viewportChanged, bool zoomingIn);

  // Assembles display tasks for the currently cached viewport cells.
  std::vector<DrawTask> assembleScreenTasks(const Surface* surface,
                                            std::vector<Rect>* skippedRects);

  // Scans viewport cells, creates missing tile tasks and returns display tasks for the frame.
  std::vector<DrawTask> collectScreenTasks(const Surface* surface,
                                           const std::vector<Rect>& dirtyRects,
                                           std::vector<DrawTask>* tileTasks,
                                           std::vector<Rect>* skippedRects, bool* needsMoreFrames);

 private:
  bool getScreenTileRange(const Surface* surface, Rect* renderRect, TileRange* range) const;

  void scanViewportCells(const Rect& renderRect, const TileRange& range,
                         std::vector<DrawTask>* screenTasks, std::vector<Rect>* skippedRects,
                         std::vector<std::pair<int, int>>* missingCells,
                         std::vector<std::pair<int, int>>* pendingCells) const;

  void classifyMissingCells(const std::vector<std::pair<int, int>>& missingCells,
                            const std::vector<Rect>& dirtyRects, bool useFallback,
                            int* refineBudget, std::vector<std::pair<int, int>>* dirtyCells,
                            std::vector<bool>* mandatoryCells,
                            std::vector<std::pair<int, int>>* fallbackCells) const;

  static void moveMandatoryCellsFirst(std::vector<std::pair<int, int>>* dirtyCells,
                                      std::vector<bool>* mandatoryCells);

  void appendRasterTasks(std::vector<std::shared_ptr<Tile>> freeTiles, const TileRange& range,
                         const std::vector<std::pair<int, int>>& dirtyCells,
                         const std::vector<bool>& mandatoryCells, bool continuous, bool useFallback,
                         const Rect& renderRect, std::vector<DrawTask>* screenTasks,
                         std::vector<DrawTask>* tileTasks) const;

  TileStorage* storage = nullptr;
  const DisplayListRenderParams& params;
  Rect renderBounds = {};
  float zoomScale = 1.0f;
  int fallbackLevels = 0;
  Point mousePosition = {};
  bool viewportChanged = false;
  bool zoomingIn = false;
};
}  // namespace tgfx
