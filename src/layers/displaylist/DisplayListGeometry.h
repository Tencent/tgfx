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

  int endX() const {
    return startX + countX;
  }

  int endY() const {
    return startY + countY;
  }
};

// Maps dirty regions to surface pixels, expands for antialiasing and optionally clips/decomposes.
std::vector<Rect> MapDirtyRegions(const std::vector<Rect>& dirtyRegions, const Matrix& viewMatrix,
                                  bool decompose = false, const Rect* clipRect = nullptr);

// Returns the viewport rectangle in zoom space, i.e. the surface rect before the content offset is
// applied.
Rect GetViewportRect(const Surface* surface, const Point& contentOffset);

/**
 * Returns the part of the viewport that lies under the content, in zoomed cells. Only the cells
 * inside it get a tile, so the viewport outside the content never counts as a hole.
 */
Rect GetVisibleContentRect(const Rect& viewportRect, const Rect& renderBounds, float zoomScale);

// Maps a zoom-space rect to world coordinates and rounds it out.
Rect MapZoomRectToWorld(const Rect& zoomRect, const Matrix& inverseViewMatrix);

// Maps a rect in the zoom grid to viewport-local surface pixels. The large grid offset is applied
// in double precision so the resulting float rect keeps subpixel precision at high zoom scales.
Rect MapZoomRectToViewport(const Rect& zoomRect, const Point& viewportOrigin);

// Returns the tile index range intersecting the given rect.
TileRange GetTileRange(const Rect& rect, int tileSize);

// Returns the tile rect at the given tile coordinates clipped to clipRect, or an empty rect when
// they do not intersect.
Rect GetClippedTileRect(int tileX, int tileY, int tileSize, const Rect& clipRect);
}  // namespace tgfx
