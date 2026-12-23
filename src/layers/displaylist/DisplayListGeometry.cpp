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

#include "layers/displaylist/DisplayListGeometry.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include "core/utils/DecomposeRects.h"
#include "core/utils/MathExtra.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Surface.h"

namespace tgfx {
namespace {
constexpr float DIRTY_REGION_ANTIALIAS_MARGIN = 0.5f;
}  // namespace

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

Rect MapZoomRectToViewport(const Rect& zoomRect, const Point& viewportOrigin) {
  const auto left = static_cast<double>(zoomRect.left) - static_cast<double>(viewportOrigin.x);
  const auto top = static_cast<double>(zoomRect.top) - static_cast<double>(viewportOrigin.y);
  const auto right = static_cast<double>(zoomRect.right) - static_cast<double>(viewportOrigin.x);
  const auto bottom = static_cast<double>(zoomRect.bottom) - static_cast<double>(viewportOrigin.y);
  return Rect::MakeLTRB(static_cast<float>(left), static_cast<float>(top),
                        static_cast<float>(right), static_cast<float>(bottom));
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

TileRange GetTileRange(const DoubleRect& rect, int tileSize) {
  const auto tileSizeDouble = static_cast<double>(tileSize);
  constexpr auto minValue = static_cast<double>(std::numeric_limits<int>::min());
  constexpr auto maxValue = static_cast<double>(std::numeric_limits<int>::max());
  const auto startX = std::floor(std::clamp(rect.left / tileSizeDouble, minValue, maxValue));
  const auto startY = std::floor(std::clamp(rect.top / tileSizeDouble, minValue, maxValue));
  const auto endX = std::ceil(std::clamp(rect.right / tileSizeDouble, minValue, maxValue));
  const auto endY = std::ceil(std::clamp(rect.bottom / tileSizeDouble, minValue, maxValue));
  return {static_cast<int>(startX), static_cast<int>(startY),
          static_cast<int>(std::clamp(endX - startX, minValue, maxValue)),
          static_cast<int>(std::clamp(endY - startY, minValue, maxValue))};
}

Rect GetClippedTileRect(int tileX, int tileY, int tileSize, const Rect& clipRect) {
  auto rect = Rect::MakeXYWH(tileX * tileSize, tileY * tileSize, tileSize, tileSize);
  if (!rect.intersect(clipRect)) {
    return Rect::MakeEmpty();
  }
  return rect;
}
}  // namespace tgfx
