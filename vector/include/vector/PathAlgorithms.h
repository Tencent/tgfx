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
#include <cstddef>
#include <cstdint>
#include <vector>

namespace tgfx::evaluation {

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

struct EllipseExtent {
  float width = 0;
  float height = 0;
};

enum class DashMode : uint8_t { None, Fixed, Adaptive };
enum class DashPatternResult : uint8_t { NoDash, NoCutout, Pattern, Invalid };

struct DashPattern {
  std::vector<float> intervals = {};
  DashMode mode = DashMode::None;
};

enum class StrokeAlignMode : uint8_t { Center, Inside, Outside };
enum class StrokeCoverageOp : uint8_t { None, IntersectOriginal, DifferenceOriginal };
enum class StrokeClipMode : uint8_t { None, ClipOriginal, ClipInverseOriginal };

struct StrokeAlignmentPlan {
  float widthScale = 1.0f;
  StrokeCoverageOp coverage = StrokeCoverageOp::None;
  StrokeClipMode clipMode = StrokeClipMode::None;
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
// Returns true when fillRule is valid, every verb owns its complete point list, conic weights
// match Conic verbs, and every point and weight is finite. An empty geometry is valid.
bool ValidatePathGeometry(const PathGeometry& geometry);
// Unified conversion ceiling applied before reserving PathGeometry storage when copying a
// PathKit path. Outputs above this count are rejected instead of partially written.
constexpr size_t MaxPathGeometryPointCount = 1000000;
// Clamps each ellipse axis to the shared positive minimum. Returns false without changing
// outExtent when outExtent is null or an axis is non-finite.
bool ResolveEllipseExtent(float width, float height, EllipseExtent* outExtent);
bool BuildRectangleOutline(float centerX, float centerY, float width, float height,
                           const CornerRoundness& cornerRoundness, bool reversed,
                           PathGeometry* outPath);
// Builds Move + 4 Conic + Close starting at the top vertex, clockwise unless reversed, with each
// axis clamped by ResolveEllipseExtent. Returns false without changing outPath on failure.
bool BuildEllipseOutline(float centerX, float centerY, float width, float height, bool reversed,
                         PathGeometry* outPath);
// Expands odd dash lists, merges Square gaps no wider than strokeWidth, and selects the mode from
// adaptive. When the trailing merge wraps across the pattern boundary while a long gap remains,
// the expanded intervals are kept so the pattern period and dash phase stay unchanged. Returns
// NoDash for empty input, NoCutout for a solid result, Invalid without changing outPattern for
// null out, non-finite or negative values, zero total, or overflowing counts/sums.
DashPatternResult ResolveDashPattern(const std::vector<float>& dashes, float strokeWidth,
                                     bool squareCap, bool adaptive, DashPattern* outPattern);
// Maps a finite stroke width and alignment to the shared expanded-width and coverage plan.
// Non-positive widths are a valid no-stroke plan (widthScale 0); invalid input leaves outPlan
// unchanged and returns false.
bool PlanStrokeAlignment(float strokeWidth, StrokeAlignMode align, StrokeAlignmentPlan* outPlan);
bool MeasureTrimLength(const PathGeometry& path, float* outLength);
// Reverses contour order and direction while preserving fillRule. Returns false without changing
// outPath when outPath is null or the geometry is malformed or non-finite.
bool ReversePathGeometry(const PathGeometry& path, PathGeometry* outPath);
TrimRangeClass ClassifyTrimRange(float start, float end);
TrimPathResult TrimPathByLength(const PathGeometry& path, float start, float end,
                                PathGeometry* outPath);
bool PlanContinuousTrim(const std::vector<float>& orderedLengths, float start, float end,
                        std::vector<TrimSlotPlan>* outSlots);

// Measures every slot, plans the continuous trim and dispatches slots in original order.
// Host supplies slotCount(), measure(index, outLength), drop(index), reverse(index) and
// apply(index, localStart, localEnd); Keep slots are not reported. Returns false when measuring,
// planning or a callback fails without applying any caller-specific cleanup.
template <typename Host>
bool ApplyContinuousTrim(Host* host, float start, float end) {
  if (host == nullptr) {
    return false;
  }
  const size_t slotCount = host->slotCount();
  std::vector<float> lengths(slotCount, 0.0f);
  for (size_t i = 0; i < slotCount; ++i) {
    if (!host->measure(i, &lengths[i])) {
      return false;
    }
  }
  std::vector<TrimSlotPlan> slots = {};
  if (!PlanContinuousTrim(lengths, start, end, &slots) || slots.size() != slotCount) {
    return false;
  }
  for (size_t i = 0; i < slotCount; ++i) {
    const auto& slot = slots[i];
    switch (slot.action) {
      case TrimSlotAction::Keep:
        continue;
      case TrimSlotAction::Drop:
        if (!host->drop(i)) {
          return false;
        }
        break;
      case TrimSlotAction::Apply:
        if (slot.reverseInput && !host->reverse(i)) {
          return false;
        }
        if (!host->apply(i, slot.localStart, slot.localEnd)) {
          return false;
        }
        break;
      default:
        return false;
    }
  }
  return true;
}

}  // namespace tgfx::evaluation
