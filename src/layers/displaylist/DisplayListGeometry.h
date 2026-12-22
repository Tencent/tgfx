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
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class Matrix;
class Surface;

struct TileRange {
  int startX = 0;
  int startY = 0;
  int countX = 0;
  int countY = 0;
};

std::vector<Rect> MapDirtyRegions(const std::vector<Rect>& dirtyRegions, const Matrix& viewMatrix,
                                  bool decompose = false, const Rect* clipRect = nullptr);

// Returns the viewport rectangle in zoom space, i.e. the surface rect before the content offset is
// applied.
Rect GetViewportRect(const Surface* surface, const Point& contentOffset);

/**
 * Returns the part of the viewport that lies under the content, in the zoomed grid. Only the cells
 * inside it get a tile, so the viewport outside the content never counts as a hole.
 */
Rect GetVisibleContentRect(const Rect& viewportRect, const Rect& renderBounds, float zoomScale);

Rect MapZoomRectToWorld(const Rect& zoomRect, const Matrix& inverseViewMatrix);

TileRange GetTileRange(const Rect& rect, int tileSize);

Rect GetClippedTileRect(int tileX, int tileY, int tileSize, const Rect& clipRect);
}  // namespace tgfx
