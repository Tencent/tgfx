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

#include <array>
#include "tgfx/core/Path.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/Size.h"

namespace tgfx {
/**
 * Builds a rounded rectangle outline centered at center. cornerRoundness holds the radius for each
 * corner in [top-left, top-right, bottom-right, bottom-left] order, applied to both axes. Width
 * and height are clamped to a small positive extent. Returns false without changing outPath when
 * outPath is null or an input value is non-finite.
 */
bool MakeRectangleOutline(const Point& center, const Size& size,
                          const std::array<float, 4>& cornerRoundness, bool reversed,
                          Path* outPath);

/**
 * Normalizes per-corner radii for sortedBounds. A corner with a negative component becomes (0, 0),
 * adjacent radii are scaled down proportionally when they overflow the shared edge, and radii
 * absorbed by float addition are cleared. radii are ordered [top-left, top-right, bottom-right,
 * bottom-left]. Returns false without changing outRadii when outRadii is null or an input value is
 * non-finite or overflows.
 */
bool NormalizeRRectRadii(const Rect& sortedBounds, const std::array<Point, 4>& radii,
                         std::array<Point, 4>* outRadii);
}  // namespace tgfx
