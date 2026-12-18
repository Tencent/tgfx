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
#include <cstdint>
#include <vector>

namespace tgfxPath {

enum class PathVerb : uint8_t { Move, Line, Quad, Conic, Cubic, Close };

enum class FillRule : uint8_t { Winding, EvenOdd, InverseWinding, InverseEvenOdd };

struct PathPoint {
  float x = 0;
  float y = 0;
};

struct PathBounds {
  float left = 0;
  float top = 0;
  float right = 0;
  float bottom = 0;
};

// Corner order: upper-left, upper-right, lower-right, lower-left.
using CornerRadii = std::array<PathPoint, 4>;
using CornerRoundness = std::array<float, 4>;

struct PathGeometry {
  std::vector<PathVerb> verbs = {};
  // Each verb stores its complete point list: Move 1, Line 2, Quad 3, Conic 3, Cubic 4, Close 0.
  std::vector<PathPoint> points = {};
  // One weight for every Conic verb, in verb order.
  std::vector<float> conicWeights = {};
  FillRule fillRule = FillRule::Winding;

  void clear();
  bool empty() const;
};

enum class TrimRangeClass : uint8_t { Invalid, Unchanged, NeedsEvaluation };
enum class TrimPathResult : uint8_t { Invalid, Unchanged, Empty, Path };
enum class TrimSlotAction : uint8_t { Keep, Drop, Apply };

struct TrimSlotPlan {
  TrimSlotAction action = TrimSlotAction::Keep;
  bool reverseInput = false;
  float localStart = 0;
  float localEnd = 0;
};

bool NormalizeRRectRadii(const PathBounds& sortedBounds, const CornerRadii& radii,
                         CornerRadii* outRadii);
bool BuildRectangleOutline(float centerX, float centerY, float width, float height,
                           const CornerRoundness& cornerRoundness, bool reversed,
                           PathGeometry* outPath);
bool MeasureTrimLength(const PathGeometry& path, float* outLength);
TrimRangeClass ClassifyTrimRange(float start, float end);
TrimPathResult TrimPathByLength(const PathGeometry& path, float start, float end,
                                PathGeometry* outPath);
bool PlanContinuousTrim(const std::vector<float>& orderedLengths, float start, float end,
                        std::vector<TrimSlotPlan>* outSlots);

}  // namespace tgfxPath
