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
enum class ScreenCellState { Drawn, Pending, Blank, Missing };

class BlankTileSet;
class DrawTask;
class Matrix;
class Surface;
class Tile;
class TilePool;
struct DisplayListRenderParams;

// Returns the top-left corner of the viewport in zoom grid space.
Point GetViewportOrigin(const DisplayListRenderParams& params);

bool TaskReferencesTile(const DrawTask& task, const std::shared_ptr<Tile>& tile);

bool HasQueuedTileTask(const std::vector<DrawTask>& tasks, const std::shared_ptr<Tile>& tile,
                       float rasterScale, bool requireSingleTile);

std::vector<Rect> GetNonIntersectingRects(const Rect& a, const Rect& b);

std::vector<std::pair<int, int>> GenerateTiles(int startX, int endX, int startY, int endY);

std::vector<std::pair<int, int>> GetSortedTiles(int startX, int endX, int startY, int endY,
                                                int tileSize, const Point& mousePosition);

bool CompareDrawTaskSourceIndex(const DrawTask& a, const DrawTask& b);

void SortOptionalTasksByTreeLevel(std::vector<size_t>* order,
                                  const std::vector<DrawTask>& tileTasks);

bool IntersectsAnyRect(const Rect& rect, const std::vector<Rect>& rects);

std::vector<std::shared_ptr<Tile>> GetTilesUnderRect(const TilePool* tilePool, float rasterScale,
                                                     int tileSize, const Rect& rect,
                                                     bool* continuous);

ScreenCellState DispatchScreenCell(TilePool* tilePool, const BlankTileSet* blankTiles,
                                   float zoomScale, int tileSize, const Rect& renderRect,
                                   const Point& viewportOrigin, const std::pair<int, int>& cell,
                                   std::vector<DrawTask>* screenTasks,
                                   std::vector<Rect>* skippedRects);

DrawTask MakeScreenTask(const std::shared_ptr<Tile>& tile, int tileSize, const Rect& renderRect,
                        const Point& viewportOrigin);

float GetTileDrawGeometry(const DrawTask& task, Matrix* viewMatrix, Rect* clipRect);

bool CoversRect(const TilePool& tilePool, const BlankTileSet& blankTiles, float rasterScale,
                int tileSize, const Rect& rect);

bool IsFallbackScale(float rasterScale, int baseLevel, int levelCount);
}  // namespace tgfx
