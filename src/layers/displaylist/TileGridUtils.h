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
#include <utility>
#include <vector>
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
enum class ScreenCellState { Drawn, Pending, Blank, Missing };

class BlankTileSet;
class DrawTask;
class Matrix;
class Tile;
class TilePool;

bool TaskReferencesTile(const DrawTask& task, const std::shared_ptr<Tile>& tile);

bool TaskFullyCoversTile(const DrawTask& task, const std::shared_ptr<Tile>& tile);

bool HasQueuedTileTask(const std::vector<DrawTask>& tasks, const std::shared_ptr<Tile>& tile,
                       float rasterScale, bool requireSingleTile);

std::vector<Rect> GetNonIntersectingRects(const Rect& a, const Rect& b);

std::vector<std::pair<int, int>> GenerateGridTiles(int startX, int endX, int startY, int endY);

std::vector<std::pair<int, int>> GetSortedTiles(int startX, int endX, int startY, int endY,
                                                int tileSize, const Point& mousePosition);

bool CompareDrawTaskSourceIndex(const DrawTask& a, const DrawTask& b);

void SortOptionalTasksByTreeLevel(std::vector<size_t>* order,
                                  const std::vector<DrawTask>& tileTasks);

Rect GetClippedGridRect(const std::pair<int, int>& grid, int tileSize, const Rect& clipRect);

size_t CountViewportTiles(int width, int height, float tileSize);

bool IntersectsAnyRect(const Rect& rect, const std::vector<Rect>& rects);

std::vector<std::shared_ptr<Tile>> GetTilesUnderRect(const TilePool* tilePool, float rasterScale,
                                                     int tileSize, const Rect& rect,
                                                     bool* continuous);

void GetAtlasTileGrid(int tileCount, int* countX, int* countY);

ScreenCellState ClassifyCell(TilePool* tilePool, const BlankTileSet* blankTiles, float zoomScale,
                             int tileX, int tileY, std::shared_ptr<Tile>* tileOut = nullptr);

ScreenCellState DispatchScreenCell(TilePool* tilePool, const BlankTileSet* blankTiles,
                                   float zoomScale, int tileSize, const Rect& renderRect,
                                   const std::pair<int, int>& grid,
                                   std::vector<DrawTask>* screenTasks,
                                   std::vector<Rect>* skippedRects);

float GetTileDrawGeometry(const DrawTask& task, Matrix* viewMatrix, Rect* clipRect);

bool CoversRect(const TilePool& tilePool, const BlankTileSet& blankTiles, float rasterScale,
                int tileSize, const Rect& rect);

bool IsFallbackScale(float rasterScale, int baseLevel, int levelCount);
}  // namespace tgfx
