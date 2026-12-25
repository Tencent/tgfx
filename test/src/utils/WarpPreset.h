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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <array>
#include <optional>
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Path.h"

namespace tgfx {

enum class WarpPresetType {
  HeightStretch,
  WidthStretch,
  Bend,
  Arch,
  HeightSqueeze,
  Flow,
  Fan,
  Perspective,
};

struct WarpPresetParams {
  WarpPresetType type;
  float strength = 0.0f;
  float extra = 0.0f;
};

/**
 * Maps points and paths using a single preset and a shared reference rectangle.
 */
class WarpTransform {
 public:
  enum class Type {
    Matrix,
    Surface,
  };

  /**
   * Returns the mapping used by this transform. Perspective uses a matrix.
   */
  Type type() const;

  /**
   * Maps a point in the coordinate space of the reference rectangle.
   */
  Point mapPoint(const Point& point) const;

  /**
   * Returns a warped copy of the path, preserving its fill type.
   */
  Path mapPath(const Path& source) const;

 private:
  WarpTransform() = default;

  Rect bounds = {};
  Matrix matrix = {};
  std::optional<std::array<Point, 16>> controlPoints = std::nullopt;

  friend class WarpPreset;
};

class WarpPreset {
 public:
  /**
   * Creates a transform for points and paths sharing the same bounds, such as glyphs in a
   * paragraph. Empty bounds produce the identity transform.
   */
  static WarpTransform MakeTransform(const Rect& bounds, const WarpPresetParams& params);

  /**
   * Warps a single path using the supplied reference bounds in the path's coordinate space.
   * Empty bounds leave the path unchanged.
   */
  static Path WarpPath(const Path& path, const Rect& bounds, const WarpPresetParams& params);
};

}  // namespace tgfx
