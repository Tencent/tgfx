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

enum class WarpType {
  Matrix,
  Surface,
};

/**
 * Warps points and paths using a matrix or a Bézier surface.
 */
class Warper {
 public:
  /**
   * Creates a warper from a preset and its reference bounds. Empty bounds produce the identity
   * transform.
   */
  static Warper MakeFromPreset(const Rect& bounds, const WarpPresetParams& params);

  /**
   * Returns the warp type. Perspective uses a matrix.
   */
  WarpType type() const;

  /**
   * Returns the mapped point. The input and output points use the same coordinate space as
   * the reference bounds.
   */
  Point mapPoint(const Point& point) const;

  /**
   * Returns a warped copy of the path, preserving its fill type. The input and output paths
   * use the same coordinate space as the reference bounds.
   */
  Path mapPath(const Path& source) const;

 private:
  Warper() = default;

  Rect bounds = {};
  Matrix matrix = {};
  std::optional<std::array<Point, 16>> controlPoints = std::nullopt;
};

}  // namespace tgfx
