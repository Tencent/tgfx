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

#include "layers/displaylist/DisplayListUtils.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include "core/utils/DecomposeRects.h"
#include "core/utils/MathExtra.h"
#include "layers/TilePool.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Surface.h"

namespace tgfx {
float ToZoomScaleFloat(int64_t zoomScaleInt, int64_t precision) {
  if (zoomScaleInt < 0) {
    return static_cast<float>(precision) / static_cast<float>(-zoomScaleInt);
  }
  return static_cast<float>(zoomScaleInt) / static_cast<float>(precision);
}

int64_t ToZoomScaleInt(float zoomScaleFloat, int64_t precision) {
  if (zoomScaleFloat < 0.0f || FloatNearlyZero(zoomScaleFloat)) {
    return 0;
  }
  if (zoomScaleFloat < 1.0f) {
    return -static_cast<int64_t>(std::roundf(static_cast<float>(precision) / zoomScaleFloat));
  }
  return static_cast<int64_t>(std::roundf(static_cast<float>(precision) * zoomScaleFloat));
}

int64_t ChangeZoomScalePrecision(int64_t zoomScaleInt, int oldPrecision, int newPrecision) {
  return static_cast<int64_t>(
      std::roundf(static_cast<float>(zoomScaleInt) * static_cast<float>(newPrecision) /
                  static_cast<float>(oldPrecision)));
}

std::vector<Rect> MapDirtyRegions(const std::vector<Rect>& dirtyRegions, const Matrix& viewMatrix,
                                  bool decompose, const Rect* clipRect) {
  std::vector<Rect> dirtyRects = {};
  dirtyRects.reserve(dirtyRegions.size());
  for (auto& region : dirtyRegions) {
    auto dirtyRect = viewMatrix.mapRect(region);
    if (dirtyRect.isEmpty()) {
      continue;
    }
    // Expand by 0.5 pixels to preserve antialiasing results.
    dirtyRect.outset(DIRTY_REGION_ANTIALIAS_MARGIN, DIRTY_REGION_ANTIALIAS_MARGIN);
    // Snap to pixel boundaries to avoid subpixel clipping artifacts.
    dirtyRect.roundOut();
    if (!clipRect || dirtyRect.intersect(*clipRect)) {
      dirtyRects.push_back(dirtyRect);
    }
  }
  if (decompose) {
    DecomposeRects(dirtyRects.data(), dirtyRects.size());
  }
  return dirtyRects;
}

// Returns the viewport rectangle in zoom space, i.e. the surface rect before the content offset
// is applied.
Rect GetViewportRect(const Surface* surface, const Point& contentOffset) {
  auto rect = Rect::MakeWH(surface->width(), surface->height());
  rect.offset(-contentOffset.x, -contentOffset.y);
  return rect;
}

Rect GetVisibleContentRect(const Rect& viewportRect, const Rect& renderBounds, float zoomScale) {
  auto contentRect = renderBounds;
  contentRect.scale(zoomScale, zoomScale);
  contentRect.roundOut();
  if (!contentRect.intersect(viewportRect)) {
    contentRect.setEmpty();
  }
  return contentRect;
}

Rect MapZoomRectToWorld(const Rect& zoomRect, const Matrix& inverseViewMatrix) {
  auto worldRect = inverseViewMatrix.mapRect(zoomRect);
  worldRect.roundOut();
  return worldRect;
}

TileRange GetTileRange(const Rect& rect, int tileSize) {
  auto tileSizeFloat = static_cast<float>(tileSize);
  TileRange range = {};
  range.startX = FloatFloorToInt(rect.left / tileSizeFloat);
  range.startY = FloatFloorToInt(rect.top / tileSizeFloat);
  range.countX = FloatCeilToInt(rect.right / tileSizeFloat) - range.startX;
  range.countY = FloatCeilToInt(rect.bottom / tileSizeFloat) - range.startY;
  return range;
}

int ComputeMaxTreeLevel(int64_t minFallbackScaleInt, int64_t zoomScalePrecision) {
  if (minFallbackScaleInt == 0) {
    return std::numeric_limits<int>::max();
  }
  // The coarsest level whose raster scale 2^-level is not below minFallbackScale().
  return GetTileLevel(ToZoomScaleFloat(minFallbackScaleInt, zoomScalePrecision));
}
Rect GetClippedGridRect(const std::pair<int, int>& grid, int tileSize, const Rect& clipRect) {
  auto rect = Rect::MakeXYWH(grid.first * tileSize, grid.second * tileSize, tileSize, tileSize);
  rect.intersect(clipRect);
  return rect;
}
}  // namespace tgfx
