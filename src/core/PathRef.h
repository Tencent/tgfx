/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include <atomic>
#include <optional>
#include "gpu/resources/ResourceKey.h"
#include "tgfx/core/PathTypes.h"
#include "tgfx/core/RRect.h"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-conversion"
#pragma clang diagnostic ignored "-Wimplicit-int-conversion"
#include "pathkit.h"
#pragma clang diagnostic pop

namespace tgfx {
class Path;
struct Rect;

class PathRef {
 public:
  static const pk::SkPath& ReadAccess(const Path& path);

  static pk::SkPath& WriteAccess(Path& path, bool resetToGeneral = true);

  static UniqueKey GetUniqueKey(const Path& path);

  /**
   * Returns whether matching non-inverse rules and disjoint bounds allow a union by concatenation.
   */
  static bool UnionsByConcatenation(PathFillType firstFillType, const Rect& firstBounds,
                                    PathFillType secondFillType, const Rect& secondBounds);

  /**
   * Combines paths, concatenating their outlines when concatenate is true. Returns false on
   * failure without changing destination.
   */
  static bool AddPath(Path& destination, const Path& source, PathOp op, bool concatenate);

  /**
   * Unions source into destination for callers that only need the combined filled area. Non-inverse
   * sources with empty bounds are skipped, and a non-inverse destination with empty bounds takes
   * the source outline and fill rule as is, so later operands with disjoint bounds can concatenate.
   * Returns false on failure without changing destination.
   */
  static bool AccumulateUnion(Path& destination, const Path& source);

  PathRef() = default;

  PathRef(const pk::SkPath& path, std::optional<RRect::Type> rRectType, float smoothness)
      : path(path), rRectType(rRectType), smoothness(smoothness) {
  }

  ~PathRef();

  Rect getBounds();

  /**
   * Returns whether both paths carry the same recorded RRect type and smoothness.
   */
  static bool HasSameShapeInfo(const Path& a, const Path& b);

 private:
  void setShapeInfo(RRect::Type newType, float newSmoothness = 0.0f);
  void clearShapeInfo();

  LazyUniqueKey uniqueKey = {};
  std::atomic<Rect*> bounds = {nullptr};
  pk::SkPath path = {};
  std::optional<RRect::Type> rRectType = std::nullopt;
  // Valid only when rRectType has a value.
  float smoothness = 0.0f;

  friend bool operator==(const Path& a, const Path& b);
  friend bool operator!=(const Path& a, const Path& b);
  friend class Path;
};
}  // namespace tgfx
