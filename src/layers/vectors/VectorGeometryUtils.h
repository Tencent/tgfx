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

#include <algorithm>
#include <array>
#include "tgfx/core/Path.h"
#include "tgfx/core/PathGeometry.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/RRect.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Size.h"

namespace tgfx::detail {

// Minimum extent applied to each rectangle axis before smoothing corners.
inline constexpr float RectangleMinExtent = 5e-3f;

// Builds the rectangle outline shared by Rectangle's element path and the shared vector recorder.
// Positive smoothness builds a smoothed RRect with the same minimum extent clamp; otherwise the
// shared MakeRectangleOutline path is used. Returns false without writing the path when the
// outline cannot be resolved; outPath must remain valid for the call.
inline bool BuildRectangleGeometryPath(const Point& position, const Size& size,
                                       const std::array<float, 4>& roundness, float smoothness,
                                       bool reversed, Path* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  if (smoothness > 0.0f) {
    const auto width = std::max(size.width, RectangleMinExtent);
    const auto height = std::max(size.height, RectangleMinExtent);
    const auto halfWidth = width * 0.5f;
    const auto halfHeight = height * 0.5f;
    const auto rect =
        Rect::MakeXYWH(position.x - halfWidth, position.y - halfHeight, width, height);
    const std::array<Point, 4> radii = {{{roundness[0], roundness[0]},
                                         {roundness[1], roundness[1]},
                                         {roundness[2], roundness[2]},
                                         {roundness[3], roundness[3]}}};
    const auto rRect = RRect::MakeRectRadii(rect, radii, smoothness);
    outPath->addRRect(rRect, reversed, 2);
    return true;
  }
  return MakeRectangleOutline(position, size, roundness, reversed, outPath);
}

// Builds the ellipse outline shared by Ellipse's element path and the shared vector recorder.
// Returns false without changing outPath for null output, non-finite input or collapsed bounds.
inline bool BuildEllipseGeometryPath(const Point& position, const Size& size, bool reversed,
                                     Path* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  return MakeEllipseOutline(position, size, reversed, outPath);
}

}  // namespace tgfx::detail
