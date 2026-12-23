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

/**
 * A rect in double precision for converting rects between grid spaces at large zoom scales, where
 * a float round trip can move a boundary by a pixel.
 */
struct DoubleRect {
  double left = 0.0;
  double top = 0.0;
  double right = 0.0;
  double bottom = 0.0;

  static DoubleRect FromRect(const Rect& rect) {
    return {rect.left, rect.top, rect.right, rect.bottom};
  }

  static DoubleRect FromTileCell(int tileX, int tileY, int tileSize) {
    const auto tileSizeDouble = static_cast<double>(tileSize);
    const auto tileLeft = static_cast<double>(tileX) * tileSizeDouble;
    const auto tileTop = static_cast<double>(tileY) * tileSizeDouble;
    return {tileLeft, tileTop, tileLeft + tileSizeDouble, tileTop + tileSizeDouble};
  }

  static bool Intersects(const DoubleRect& a, const DoubleRect& b) {
    const auto L = a.left > b.left ? a.left : b.left;
    const auto R = a.right < b.right ? a.right : b.right;
    const auto T = a.top > b.top ? a.top : b.top;
    const auto B = a.bottom < b.bottom ? a.bottom : b.bottom;
    return L < R && T < B;
  }

  DoubleRect makeScaled(double sx, double sy) const {
    return {left * sx, top * sy, right * sx, bottom * sy};
  }

  DoubleRect makeOffset(double dx, double dy) const {
    return {left + dx, top + dy, right + dx, bottom + dy};
  }

  bool intersect(const DoubleRect& other) {
    const auto L = left > other.left ? left : other.left;
    const auto R = right < other.right ? right : other.right;
    const auto T = top > other.top ? top : other.top;
    const auto B = bottom < other.bottom ? bottom : other.bottom;
    if (!(L < R && T < B)) {
      return false;
    }
    left = L;
    top = T;
    right = R;
    bottom = B;
    return true;
  }

  Rect toRect() const {
    return Rect::MakeLTRB(static_cast<float>(left), static_cast<float>(top),
                          static_cast<float>(right), static_cast<float>(bottom));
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

TileRange GetTileRange(const DoubleRect& rect, int tileSize);

// Returns the tile rect at the given tile coordinates clipped to clipRect, or an empty rect when
// they do not intersect.
Rect GetClippedTileRect(int tileX, int tileY, int tileSize, const Rect& clipRect);
}  // namespace tgfx
