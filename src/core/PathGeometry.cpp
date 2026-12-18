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

#include "tgfx/core/PathGeometry.h"
#include <cstddef>
#include "PathKitBridge.h"
#include "core/PathRef.h"

namespace tgfx {

bool MakeRectangleOutline(const Point& center, const Size& size,
                          const std::array<float, 4>& cornerRoundness, bool reversed,
                          Path* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  pk::SkPath skPath;
  if (!tgfxPath::detail::BuildRectangleOutlineSkPath(center.x, center.y, size.width, size.height,
                                                     cornerRoundness, reversed, &skPath)) {
    return false;
  }
  PathRef::WriteAccess(*outPath) = skPath;
  return true;
}

bool NormalizeRRectRadii(const Rect& sortedBounds, const std::array<Point, 4>& radii,
                         std::array<Point, 4>* outRadii) {
  if (outRadii == nullptr) {
    return false;
  }
  const tgfxPath::PathBounds bounds = {sortedBounds.left, sortedBounds.top, sortedBounds.right,
                                       sortedBounds.bottom};
  tgfxPath::CornerRadii inputRadii = {};
  for (size_t i = 0; i < radii.size(); ++i) {
    inputRadii[i] = {radii[i].x, radii[i].y};
  }
  tgfxPath::CornerRadii normalizedRadii = {};
  if (!tgfxPath::NormalizeRRectRadii(bounds, inputRadii, &normalizedRadii)) {
    return false;
  }
  std::array<Point, 4> normalized = {};
  for (size_t i = 0; i < normalized.size(); ++i) {
    normalized[i] = Point::Make(normalizedRadii[i].x, normalizedRadii[i].y);
  }
  *outRadii = normalized;
  return true;
}

}  // namespace tgfx
