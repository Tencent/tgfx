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

#include "vector/PathAlgorithms.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>
#include "PathKitBridge.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-conversion"
#pragma clang diagnostic ignored "-Wimplicit-int-conversion"
#include <include/core/SkPathBuilder.h>
#include <include/core/SkPathMeasure.h>
#include <include/core/SkPathTypes.h>
#include <include/core/SkRRect.h>
#include <include/core/SkRect.h>
#pragma clang diagnostic pop

namespace tgfx::evaluation {
namespace {

constexpr float RectangleMinExtent = 5e-3f;
constexpr float EllipseMinExtent = 5e-3f;
constexpr float FloatNearlyZeroTolerance = 1.0f / (1 << 12);
constexpr double FloatMaxValue = static_cast<double>(std::numeric_limits<float>::max());
constexpr double MeasureCoordinateLimit = FloatMaxValue / 1024.0;
constexpr double MeasureConicWeightLimit =
    1.0 / (64.0 * static_cast<double>(std::numeric_limits<float>::epsilon()));
constexpr double MeasureConicProductLimit = FloatMaxValue / 64.0;
constexpr double MeasureLengthLimit = FloatMaxValue / 8.0;
constexpr double MeasureMaxSegmentsPerCurve = 4.0 * 1024.0 * 1024.0;
constexpr double MeasureMaxPointCoordinateFactor = 16.0;
constexpr double MeasureMaxSegmentLengthFactor = 4.0 * MeasureMaxPointCoordinateFactor;

struct TrimSegment {
  float start;
  float end;
};

enum class SegmentExtraction : uint8_t { Succeeded, BackendFailed };

bool IsFinitePoint(const PathPoint& point) {
  return std::isfinite(point.x) && std::isfinite(point.y);
}

bool IsFinitePoint(const pk::SkPoint& point) {
  return std::isfinite(point.fX) && std::isfinite(point.fY);
}

pk::SkPoint ToSkPoint(const PathPoint& point) {
  return pk::SkPoint::Make(point.x, point.y);
}

void FlushToZero(float& a, float& b) {
  if (a + b == a) {
    b = 0;
  }
  if (a + b == b) {
    a = 0;
  }
}

void UpdateMinScale(float a, float b, double limit, double& scale) {
  const auto sum = static_cast<double>(a) + static_cast<double>(b);
  if (sum > 0 && limit / sum < scale) {
    scale = limit / sum;
  }
}

bool NearlyZero(float value) {
  return std::fabs(value) <= FloatNearlyZeroTolerance;
}

bool NearlyEqual(float x, float y) {
  return std::fabs(x - y) <= FloatNearlyZeroTolerance;
}

bool IsValidFillRule(FillRule fillRule) {
  switch (fillRule) {
    case FillRule::Winding:
    case FillRule::EvenOdd:
    case FillRule::InverseWinding:
    case FillRule::InverseEvenOdd:
      return true;
  }
  return false;
}

bool ToSkFillType(FillRule fillRule, pk::SkPathFillType* outFillType) {
  switch (fillRule) {
    case FillRule::Winding:
      *outFillType = pk::SkPathFillType::kWinding;
      return true;
    case FillRule::EvenOdd:
      *outFillType = pk::SkPathFillType::kEvenOdd;
      return true;
    case FillRule::InverseWinding:
      *outFillType = pk::SkPathFillType::kInverseWinding;
      return true;
    case FillRule::InverseEvenOdd:
      *outFillType = pk::SkPathFillType::kInverseEvenOdd;
      return true;
  }
  return false;
}

bool ToFillRule(pk::SkPathFillType fillType, FillRule* outFillRule) {
  switch (fillType) {
    case pk::SkPathFillType::kWinding:
      *outFillRule = FillRule::Winding;
      return true;
    case pk::SkPathFillType::kEvenOdd:
      *outFillRule = FillRule::EvenOdd;
      return true;
    case pk::SkPathFillType::kInverseWinding:
      *outFillRule = FillRule::InverseWinding;
      return true;
    case pk::SkPathFillType::kInverseEvenOdd:
      *outFillRule = FillRule::InverseEvenOdd;
      return true;
  }
  return false;
}

bool HasFinitePathData(const pk::SkPath& path) {
  const int pointCount = path.countPoints();
  for (int i = 0; i < pointCount; ++i) {
    if (!IsFinitePoint(path.getPoint(i))) {
      return false;
    }
  }
  if ((path.getSegmentMasks() & pk::kConic_SkPathSegmentMask) == 0) {
    return true;
  }
  pk::SkPath::Iter iter(path, false);
  pk::SkPoint pts[4];
  for (;;) {
    const auto verb = iter.next(pts);
    if (verb == pk::SkPath::kDone_Verb) {
      break;
    }
    if (verb == pk::SkPath::kConic_Verb && !std::isfinite(iter.conicWeight())) {
      return false;
    }
  }
  return true;
}

void AppendPath(pk::SkPath* destination, const pk::SkPath& source) {
  if (destination->isEmpty() && !destination->isInverseFillType()) {
    *destination = source;
    return;
  }
  destination->addPath(source, pk::SkPath::kAppend_AddPathMode);
}

void ExtendPath(pk::SkPath* destination, const pk::SkPath& source) {
  if (destination->isEmpty() && !destination->isInverseFillType()) {
    *destination = source;
    return;
  }
  destination->addPath(source, pk::SkPath::kExtend_AddPathMode);
}

double MaxAbsCoordinate(const pk::SkPoint& point) {
  return std::max(std::fabs(static_cast<double>(point.fX)),
                  std::fabs(static_cast<double>(point.fY)));
}

// PathKit drops contours when its float length sum overflows and skips non-finite conic samples.
// Reject non-finite inputs and unprovable coordinate/conic ranges up front, then bound total length
// by worst-case subdivision leaves times a bounded chord range; no path copy or per-edge length.
bool PreflightMeasureRange(const pk::SkPath& path) {
  const int pointCount = path.countPoints();
  double maxCoordinate = 0.0;
  for (int i = 0; i < pointCount; ++i) {
    const auto point = path.getPoint(i);
    if (!IsFinitePoint(point)) {
      return false;
    }
    const double coordinate = MaxAbsCoordinate(point);
    if (coordinate > MeasureCoordinateLimit) {
      return false;
    }
    if (coordinate > maxCoordinate) {
      maxCoordinate = coordinate;
    }
  }

  double lineCount = 0.0;
  double curveCount = 0.0;
  pk::SkPath::Iter iter(path, false);
  pk::SkPoint pts[4];
  for (;;) {
    const auto verb = iter.next(pts);
    if (verb == pk::SkPath::kDone_Verb) {
      break;
    }
    switch (verb) {
      case pk::SkPath::kMove_Verb:
      case pk::SkPath::kClose_Verb:
        break;
      case pk::SkPath::kLine_Verb:
        lineCount += 1.0;
        break;
      case pk::SkPath::kQuad_Verb:
      case pk::SkPath::kCubic_Verb:
        curveCount += 1.0;
        break;
      case pk::SkPath::kConic_Verb: {
        const float weight = iter.conicWeight();
        if (!std::isfinite(weight) || weight < 0.0f ||
            static_cast<double>(weight) > MeasureConicWeightLimit) {
          return false;
        }
        double localMax = MaxAbsCoordinate(pts[0]);
        localMax = std::max(localMax, MaxAbsCoordinate(pts[1]));
        localMax = std::max(localMax, MaxAbsCoordinate(pts[2]));
        if (localMax * (1.0 + static_cast<double>(weight)) > MeasureConicProductLimit) {
          return false;
        }
        curveCount += 1.0;
        break;
      }
      default:
        return false;
    }
  }
  const double segmentCount = lineCount + curveCount * MeasureMaxSegmentsPerCurve;
  const double upperBound = segmentCount * MeasureMaxSegmentLengthFactor * maxCoordinate;
  return std::isfinite(upperBound) && upperBound <= MeasureLengthLimit;
}

SegmentExtraction ExtractSegment(pk::SkPathMeasure* measure, float start, float end,
                                 pk::SkPath* outPath) {
  if (end < start) {
    *outPath = pk::SkPath();
    return SegmentExtraction::Succeeded;
  }
  if (measure->getSegment(start, end, outPath, true)) {
    return SegmentExtraction::Succeeded;
  }
  if (start == end) {
    *outPath = pk::SkPath();
    return SegmentExtraction::Succeeded;
  }
  return SegmentExtraction::BackendFailed;
}

}  // namespace

bool ValidatePathGeometry(const PathGeometry& geometry) {
  if (!IsValidFillRule(geometry.fillRule)) {
    return false;
  }
  size_t pointCount = 0;
  size_t conicCount = 0;
  bool canDraw = false;
  for (const auto verb : geometry.verbs) {
    switch (verb) {
      case PathVerb::Move:
        pointCount += 1;
        canDraw = true;
        break;
      case PathVerb::Line:
        if (!canDraw) {
          return false;
        }
        pointCount += 2;
        break;
      case PathVerb::Quad:
        if (!canDraw) {
          return false;
        }
        pointCount += 3;
        break;
      case PathVerb::Conic:
        if (!canDraw) {
          return false;
        }
        pointCount += 3;
        ++conicCount;
        break;
      case PathVerb::Cubic:
        if (!canDraw) {
          return false;
        }
        pointCount += 4;
        break;
      case PathVerb::Close:
        if (!canDraw) {
          return false;
        }
        canDraw = false;
        break;
      default:
        return false;
    }
  }
  if (pointCount != geometry.points.size() || conicCount != geometry.conicWeights.size()) {
    return false;
  }
  for (const auto& point : geometry.points) {
    if (!IsFinitePoint(point)) {
      return false;
    }
  }
  for (const auto weight : geometry.conicWeights) {
    if (!std::isfinite(weight)) {
      return false;
    }
  }
  return true;
}

void PathGeometry::clear() {
  verbs.clear();
  points.clear();
  conicWeights.clear();
  fillRule = FillRule::Winding;
}

bool PathGeometry::empty() const {
  return verbs.empty();
}

bool NormalizeRRectRadii(const PathBounds& sortedBounds, const CornerRadii& radii,
                         CornerRadii* outRadii) {
  if (outRadii == nullptr) {
    return false;
  }
  if (!std::isfinite(sortedBounds.left) || !std::isfinite(sortedBounds.top) ||
      !std::isfinite(sortedBounds.right) || !std::isfinite(sortedBounds.bottom)) {
    return false;
  }
  for (const auto& radius : radii) {
    if (!std::isfinite(radius.x) || !std::isfinite(radius.y)) {
      return false;
    }
  }
  const float widthFloat = sortedBounds.right - sortedBounds.left;
  const float heightFloat = sortedBounds.bottom - sortedBounds.top;
  if (!std::isfinite(widthFloat) || !std::isfinite(heightFloat) || widthFloat < 0.0f ||
      heightFloat < 0.0f) {
    return false;
  }

  CornerRadii normalized = radii;
  for (auto& radius : normalized) {
    if (radius.x < 0 || radius.y < 0) {
      radius = {0.0f, 0.0f};
    }
  }

  const auto width = static_cast<double>(widthFloat);
  const auto height = static_cast<double>(heightFloat);
  double scale = 1.0;
  UpdateMinScale(normalized[0].x, normalized[1].x, width, scale);
  UpdateMinScale(normalized[1].y, normalized[2].y, height, scale);
  UpdateMinScale(normalized[2].x, normalized[3].x, width, scale);
  UpdateMinScale(normalized[3].y, normalized[0].y, height, scale);
  if (!std::isfinite(scale)) {
    return false;
  }

  if (scale < 1.0) {
    for (auto& radius : normalized) {
      radius.x = static_cast<float>(static_cast<double>(radius.x) * scale);
      radius.y = static_cast<float>(static_cast<double>(radius.y) * scale);
      if (!std::isfinite(radius.x) || !std::isfinite(radius.y)) {
        return false;
      }
    }
  }

  FlushToZero(normalized[0].x, normalized[1].x);
  FlushToZero(normalized[1].y, normalized[2].y);
  FlushToZero(normalized[2].x, normalized[3].x);
  FlushToZero(normalized[3].y, normalized[0].y);
  for (const auto& radius : normalized) {
    if (!std::isfinite(radius.x) || !std::isfinite(radius.y)) {
      return false;
    }
  }
  for (auto& radius : normalized) {
    if (radius.x <= 0 || radius.y <= 0) {
      radius = {0.0f, 0.0f};
    }
  }

  *outRadii = normalized;
  return true;
}

TrimRangeClass ClassifyTrimRange(float start, float end) {
  if (!std::isfinite(start) || !std::isfinite(end)) {
    return TrimRangeClass::Invalid;
  }
  const float range = end - start;
  if (!std::isfinite(range)) {
    return TrimRangeClass::Invalid;
  }
  if (range >= 1.0f) {
    return TrimRangeClass::Unchanged;
  }
  return TrimRangeClass::NeedsEvaluation;
}

bool ResolveEllipseExtent(float width, float height, EllipseExtent* outExtent) {
  if (outExtent == nullptr || !std::isfinite(width) || !std::isfinite(height)) {
    return false;
  }
  outExtent->width = std::max(width, EllipseMinExtent);
  outExtent->height = std::max(height, EllipseMinExtent);
  return true;
}

DashPatternResult ResolveDashPattern(const std::vector<float>& dashes, float strokeWidth,
                                     bool squareCap, bool adaptive, DashPattern* outPattern) {
  if (outPattern == nullptr) {
    return DashPatternResult::Invalid;
  }
  if (dashes.empty()) {
    outPattern->intervals.clear();
    outPattern->mode = DashMode::None;
    return DashPatternResult::NoDash;
  }
  if (!std::isfinite(strokeWidth)) {
    return DashPatternResult::Invalid;
  }
  float total = 0.0f;
  for (const float token : dashes) {
    if (!std::isfinite(token) || token < 0.0f) {
      return DashPatternResult::Invalid;
    }
    total += token;
    if (!std::isfinite(total)) {
      return DashPatternResult::Invalid;
    }
  }
  if (!(total > 0.0f)) {
    return DashPatternResult::Invalid;
  }

  const auto maxIntCount = static_cast<size_t>(std::numeric_limits<int>::max());
  const bool needsExpansion = dashes.size() % 2 != 0;
  if (dashes.size() > maxIntCount || (needsExpansion && dashes.size() > maxIntCount / 2)) {
    return DashPatternResult::Invalid;
  }
  if (needsExpansion) {
    const float doubledTotal = total + total;
    if (!std::isfinite(doubledTotal)) {
      return DashPatternResult::Invalid;
    }
  }
  const size_t expandedCount = needsExpansion ? dashes.size() * 2 : dashes.size();
  DashPattern resolved = {};
  if (expandedCount > resolved.intervals.max_size()) {
    return DashPatternResult::Invalid;
  }
  resolved.intervals.reserve(expandedCount);
  resolved.intervals.insert(resolved.intervals.end(), dashes.begin(), dashes.end());
  if (needsExpansion) {
    resolved.intervals.insert(resolved.intervals.end(), dashes.begin(), dashes.end());
  }

  if (squareCap) {
    std::vector<float> simplified = {};
    simplified.reserve(expandedCount);
    float addedPaintLength = 0.0f;
    for (size_t i = 0; i < resolved.intervals.size(); i += 2) {
      const float paintedLength = resolved.intervals[i];
      const float unpaintedLength = resolved.intervals[i + 1];
      if (unpaintedLength <= strokeWidth) {
        const float span = paintedLength + unpaintedLength;
        if (!std::isfinite(span)) {
          return DashPatternResult::Invalid;
        }
        addedPaintLength += span;
        if (!std::isfinite(addedPaintLength)) {
          return DashPatternResult::Invalid;
        }
      } else {
        const float merged = paintedLength + addedPaintLength;
        if (!std::isfinite(merged)) {
          return DashPatternResult::Invalid;
        }
        simplified.push_back(merged);
        simplified.push_back(unpaintedLength);
        addedPaintLength = 0.0f;
      }
    }
    if (simplified.empty()) {
      outPattern->intervals.clear();
      outPattern->mode = DashMode::None;
      return DashPatternResult::NoCutout;
    }
    // A trailing merge wraps across the cycle boundary; keeping the expanded intervals preserves
    // the original period and dash phase for external dashOffset.
    if (addedPaintLength == 0.0f) {
      resolved.intervals = std::move(simplified);
    }
  }

  float period = 0.0f;
  for (const float interval : resolved.intervals) {
    period += interval;
    if (!std::isfinite(period)) {
      return DashPatternResult::Invalid;
    }
  }

  resolved.mode = adaptive ? DashMode::Adaptive : DashMode::Fixed;
  *outPattern = std::move(resolved);
  return DashPatternResult::Pattern;
}

bool PlanStrokeAlignment(float strokeWidth, StrokeAlignMode align, StrokeAlignmentPlan* outPlan) {
  if (outPlan == nullptr || !std::isfinite(strokeWidth)) {
    return false;
  }
  if (strokeWidth <= 0.0f) {
    *outPlan = {};
    outPlan->widthScale = 0.0f;
    return true;
  }
  switch (align) {
    case StrokeAlignMode::Center:
      *outPlan = {1.0f, StrokeCoverageOp::None, StrokeClipMode::None};
      return true;
    case StrokeAlignMode::Inside:
      *outPlan = {2.0f, StrokeCoverageOp::IntersectOriginal, StrokeClipMode::ClipOriginal};
      return true;
    case StrokeAlignMode::Outside:
      *outPlan = {2.0f, StrokeCoverageOp::DifferenceOriginal, StrokeClipMode::ClipInverseOriginal};
      return true;
  }
  return false;
}

namespace detail {

bool PathGeometryToSkPath(const PathGeometry& geometry, pk::SkPath* outPath) {
  if (outPath == nullptr || !ValidatePathGeometry(geometry)) {
    return false;
  }
  pk::SkPathFillType fillType = pk::SkPathFillType::kWinding;
  if (!ToSkFillType(geometry.fillRule, &fillType)) {
    return false;
  }
  if (geometry.verbs.empty()) {
    pk::SkPath path;
    path.setFillType(fillType);
    *outPath = std::move(path);
    return true;
  }
  pk::SkPathBuilder builder;
  builder.setFillType(fillType);
  size_t pointIndex = 0;
  size_t weightIndex = 0;
  for (const auto verb : geometry.verbs) {
    switch (verb) {
      case PathVerb::Move:
        builder.moveTo(ToSkPoint(geometry.points[pointIndex]));
        pointIndex += 1;
        break;
      case PathVerb::Line:
        builder.lineTo(ToSkPoint(geometry.points[pointIndex + 1]));
        pointIndex += 2;
        break;
      case PathVerb::Quad:
        builder.quadTo(ToSkPoint(geometry.points[pointIndex + 1]),
                       ToSkPoint(geometry.points[pointIndex + 2]));
        pointIndex += 3;
        break;
      case PathVerb::Conic:
        builder.conicTo(ToSkPoint(geometry.points[pointIndex + 1]),
                        ToSkPoint(geometry.points[pointIndex + 2]),
                        geometry.conicWeights[weightIndex]);
        ++weightIndex;
        pointIndex += 3;
        break;
      case PathVerb::Cubic:
        builder.cubicTo(ToSkPoint(geometry.points[pointIndex + 1]),
                        ToSkPoint(geometry.points[pointIndex + 2]),
                        ToSkPoint(geometry.points[pointIndex + 3]));
        pointIndex += 4;
        break;
      case PathVerb::Close:
        builder.close();
        break;
    }
  }
  *outPath = builder.snapshot();
  return true;
}

bool SkPathToPathGeometry(const pk::SkPath& path, PathGeometry* outGeometry) {
  if (outGeometry == nullptr || !HasFinitePathData(path)) {
    return false;
  }
  FillRule fillRule = FillRule::Winding;
  if (!ToFillRule(path.getFillType(), &fillRule)) {
    return false;
  }
  size_t totalVerbs = 0;
  size_t totalPoints = 0;
  size_t totalConics = 0;
  pk::SkPoint pts[4];
  pk::SkPath::RawIter countIter(path);
  for (;;) {
    const auto verb = countIter.next(pts);
    if (verb == pk::SkPath::kDone_Verb) {
      break;
    }
    size_t pointCount = 0;
    switch (verb) {
      case pk::SkPath::kMove_Verb:
        pointCount = 1;
        break;
      case pk::SkPath::kLine_Verb:
        pointCount = 2;
        break;
      case pk::SkPath::kQuad_Verb:
        pointCount = 3;
        break;
      case pk::SkPath::kConic_Verb:
        pointCount = 3;
        ++totalConics;
        break;
      case pk::SkPath::kCubic_Verb:
        pointCount = 4;
        break;
      case pk::SkPath::kClose_Verb:
        pointCount = 0;
        break;
      default:
        return false;
    }
    if (totalVerbs >= MaxPathGeometryPointCount ||
        pointCount > MaxPathGeometryPointCount - totalPoints) {
      return false;
    }
    ++totalVerbs;
    totalPoints += pointCount;
  }
  PathGeometry geometry;
  geometry.verbs.reserve(totalVerbs);
  geometry.points.reserve(totalPoints);
  geometry.conicWeights.reserve(totalConics);
  geometry.fillRule = fillRule;
  pk::SkPath::RawIter iter(path);
  for (;;) {
    const auto verb = iter.next(pts);
    if (verb == pk::SkPath::kDone_Verb) {
      break;
    }
    PathVerb pathVerb;
    size_t pointCount = 0;
    bool isConic = false;
    switch (verb) {
      case pk::SkPath::kMove_Verb:
        pathVerb = PathVerb::Move;
        pointCount = 1;
        break;
      case pk::SkPath::kLine_Verb:
        pathVerb = PathVerb::Line;
        pointCount = 2;
        break;
      case pk::SkPath::kQuad_Verb:
        pathVerb = PathVerb::Quad;
        pointCount = 3;
        break;
      case pk::SkPath::kConic_Verb:
        pathVerb = PathVerb::Conic;
        pointCount = 3;
        isConic = true;
        break;
      case pk::SkPath::kCubic_Verb:
        pathVerb = PathVerb::Cubic;
        pointCount = 4;
        break;
      case pk::SkPath::kClose_Verb:
        pathVerb = PathVerb::Close;
        pointCount = 0;
        break;
      default:
        return false;
    }
    geometry.verbs.push_back(pathVerb);
    if (isConic) {
      const auto weight = iter.conicWeight();
      if (!std::isfinite(weight)) {
        return false;
      }
      geometry.conicWeights.push_back(weight);
    }
    for (size_t i = 0; i < pointCount; ++i) {
      if (!IsFinitePoint(pts[i])) {
        return false;
      }
      geometry.points.push_back({pts[i].fX, pts[i].fY});
    }
  }
  *outGeometry = std::move(geometry);
  return true;
}

bool BuildRectangleOutlineSkPath(float centerX, float centerY, float width, float height,
                                 const CornerRoundness& cornerRoundness, bool reversed,
                                 pk::SkPath* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  if (!std::isfinite(centerX) || !std::isfinite(centerY) || !std::isfinite(width) ||
      !std::isfinite(height)) {
    return false;
  }
  for (const auto roundness : cornerRoundness) {
    if (!std::isfinite(roundness)) {
      return false;
    }
  }
  const float clampedWidth = std::max(width, RectangleMinExtent);
  const float clampedHeight = std::max(height, RectangleMinExtent);
  const float halfWidth = clampedWidth * 0.5f;
  const float halfHeight = clampedHeight * 0.5f;
  const float left = centerX - halfWidth;
  const float top = centerY - halfHeight;
  const float right = left + clampedWidth;
  const float bottom = top + clampedHeight;
  if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) ||
      !std::isfinite(bottom)) {
    return false;
  }
  const PathBounds bounds{std::min(left, right), std::min(top, bottom), std::max(left, right),
                          std::max(top, bottom)};
  const CornerRadii radii = {{{cornerRoundness[0], cornerRoundness[0]},
                              {cornerRoundness[1], cornerRoundness[1]},
                              {cornerRoundness[2], cornerRoundness[2]},
                              {cornerRoundness[3], cornerRoundness[3]}}};
  CornerRadii normalizedRadii = {};
  if (!NormalizeRRectRadii(bounds, radii, &normalizedRadii)) {
    return false;
  }
  const pk::SkRect rect =
      pk::SkRect::MakeLTRB(bounds.left, bounds.top, bounds.right, bounds.bottom);
  const pk::SkPoint skRadii[4] = {
      pk::SkPoint::Make(normalizedRadii[0].x, normalizedRadii[0].y),
      pk::SkPoint::Make(normalizedRadii[1].x, normalizedRadii[1].y),
      pk::SkPoint::Make(normalizedRadii[2].x, normalizedRadii[2].y),
      pk::SkPoint::Make(normalizedRadii[3].x, normalizedRadii[3].y),
  };
  pk::SkRRect skRRect;
  skRRect.setRectRadii(rect, skRadii);
  pk::SkPath path;
  path.addRRect(skRRect, reversed ? pk::SkPathDirection::kCCW : pk::SkPathDirection::kCW, 2);
  if (path.isEmpty() || !HasFinitePathData(path)) {
    return false;
  }
  *outPath = std::move(path);
  return true;
}

bool BuildEllipseOutlineSkPath(float centerX, float centerY, float width, float height,
                               bool reversed, pk::SkPath* outPath) {
  if (outPath == nullptr || !std::isfinite(centerX) || !std::isfinite(centerY)) {
    return false;
  }
  EllipseExtent extent = {};
  if (!ResolveEllipseExtent(width, height, &extent)) {
    return false;
  }
  const float halfWidth = extent.width * 0.5f;
  const float halfHeight = extent.height * 0.5f;
  const float left = centerX - halfWidth;
  const float top = centerY - halfHeight;
  const float right = left + extent.width;
  const float bottom = top + extent.height;
  if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) ||
      !std::isfinite(bottom) || !(right > left) || !(bottom > top)) {
    return false;
  }
  const pk::SkRect rect = pk::SkRect::MakeLTRB(left, top, right, bottom);
  pk::SkPath path;
  path.addOval(rect, reversed ? pk::SkPathDirection::kCCW : pk::SkPathDirection::kCW, 0);
  if (path.isEmpty() || !HasFinitePathData(path)) {
    return false;
  }
  *outPath = std::move(path);
  return true;
}

bool MeasureSkPathLength(const pk::SkPath& path, float* outLength) {
  if (outLength == nullptr || !PreflightMeasureRange(path)) {
    return false;
  }
  pk::SkPathMeasure measure(path, false);
  float totalLength = 0;
  do {
    const float length = measure.getLength();
    if (!std::isfinite(length)) {
      return false;
    }
    totalLength += length;
    if (!std::isfinite(totalLength)) {
      return false;
    }
  } while (measure.nextContour());
  *outLength = totalLength;
  return true;
}

TrimPathResult TrimSkPathByLength(const pk::SkPath& path, float start, float end,
                                  pk::SkPath* outPath) {
  if (outPath == nullptr) {
    return TrimPathResult::Invalid;
  }
  const auto rangeClass = ClassifyTrimRange(start, end);
  if (rangeClass == TrimRangeClass::Invalid) {
    return TrimPathResult::Invalid;
  }
  if (!PreflightMeasureRange(path)) {
    return TrimPathResult::Invalid;
  }
  if (rangeClass == TrimRangeClass::Unchanged) {
    return TrimPathResult::Unchanged;
  }
  if (start == end) {
    outPath->reset();
    return TrimPathResult::Empty;
  }

  auto trimStart = start;
  auto trimEnd = end;
  const bool reversed = trimEnd < trimStart;
  if (reversed) {
    std::swap(trimStart, trimEnd);
  }
  const float shift = std::floor(trimStart);
  if (!std::isfinite(shift)) {
    return TrimPathResult::Invalid;
  }
  trimStart -= shift;
  trimEnd -= shift;
  if (!std::isfinite(trimStart) || !std::isfinite(trimEnd)) {
    return TrimPathResult::Invalid;
  }
  const bool wrapAround = trimEnd > 1.0f;
  const auto fillType = path.getFillType();

  pk::SkPathMeasure contourMeasure(path, false);
  float totalLength = 0;
  std::vector<float> contourLengths;
  do {
    const float length = contourMeasure.getLength();
    if (!std::isfinite(length)) {
      return TrimPathResult::Invalid;
    }
    contourLengths.push_back(length);
    totalLength += length;
    if (!std::isfinite(totalLength)) {
      return TrimPathResult::Invalid;
    }
  } while (contourMeasure.nextContour());

  if (totalLength <= 0) {
    outPath->reset();
    return TrimPathResult::Empty;
  }

  std::vector<TrimSegment> segments;
  if (wrapAround) {
    const float firstStart = trimStart * totalLength;
    const float secondEnd = (trimEnd - 1.0f) * totalLength;
    if (!std::isfinite(firstStart) || !std::isfinite(secondEnd)) {
      return TrimPathResult::Invalid;
    }
    segments.push_back({firstStart, totalLength});
    segments.push_back({0.0f, secondEnd});
  } else {
    const float segmentStart = trimStart * totalLength;
    const float segmentEnd = trimEnd * totalLength;
    if (!std::isfinite(segmentStart) || !std::isfinite(segmentEnd)) {
      return TrimPathResult::Invalid;
    }
    segments.push_back({segmentStart, segmentEnd});
  }

  std::vector<pk::SkPath> extractedPaths;
  pk::SkPathMeasure segmentMeasure(path, false);
  float accumulatedLength = 0;

  for (const float contourLength : contourLengths) {
    if (contourLength <= 0) {
      segmentMeasure.nextContour();
      continue;
    }

    const float contourStart = accumulatedLength;
    const float contourEnd = accumulatedLength + contourLength;
    if (!std::isfinite(contourEnd)) {
      return TrimPathResult::Invalid;
    }

    if (wrapAround) {
      std::vector<TrimSegment> localSegments;
      for (const auto& segment : segments) {
        if (segment.start < contourEnd && segment.end > contourStart) {
          const float localStart = std::max(0.f, segment.start - contourStart);
          const float localEnd = std::min(contourLength, segment.end - contourStart);
          if (!std::isfinite(localStart) || !std::isfinite(localEnd)) {
            return TrimPathResult::Invalid;
          }
          localSegments.push_back({localStart, localEnd});
        }
      }

      const bool needSeamlessConnection =
          localSegments.size() == 2 && segmentMeasure.isClosed() &&
          segments[0].start >= contourStart && segments[0].end <= contourEnd &&
          segments[1].start >= contourStart && segments[1].end <= contourEnd;

      if (needSeamlessConnection) {
        pk::SkPath firstSegment;
        pk::SkPath secondSegment;
        if (ExtractSegment(&segmentMeasure, localSegments[0].start, localSegments[0].end,
                           &firstSegment) != SegmentExtraction::Succeeded) {
          return TrimPathResult::Invalid;
        }
        if (ExtractSegment(&segmentMeasure, localSegments[1].start, localSegments[1].end,
                           &secondSegment) != SegmentExtraction::Succeeded) {
          return TrimPathResult::Invalid;
        }
        ExtendPath(&firstSegment, secondSegment);
        extractedPaths.push_back(std::move(firstSegment));
      } else {
        for (const auto& localSegment : localSegments) {
          pk::SkPath segmentPath;
          if (ExtractSegment(&segmentMeasure, localSegment.start, localSegment.end, &segmentPath) !=
              SegmentExtraction::Succeeded) {
            return TrimPathResult::Invalid;
          }
          extractedPaths.push_back(std::move(segmentPath));
        }
      }
    } else {
      const auto& segment = segments[0];
      if (segment.start < contourEnd && segment.end > contourStart) {
        const float localStart = std::max(0.f, segment.start - contourStart);
        const float localEnd = std::min(contourLength, segment.end - contourStart);
        if (!std::isfinite(localStart) || !std::isfinite(localEnd)) {
          return TrimPathResult::Invalid;
        }
        pk::SkPath segmentPath;
        if (ExtractSegment(&segmentMeasure, localStart, localEnd, &segmentPath) !=
            SegmentExtraction::Succeeded) {
          return TrimPathResult::Invalid;
        }
        if (NearlyZero(localStart) && NearlyEqual(localEnd, contourLength) &&
            segmentMeasure.isClosed()) {
          segmentPath.close();
        }
        extractedPaths.push_back(std::move(segmentPath));
      }
    }

    accumulatedLength = contourEnd;
    segmentMeasure.nextContour();
  }

  pk::SkPath tempPath;
  if (reversed) {
    for (auto it = extractedPaths.rbegin(); it != extractedPaths.rend(); ++it) {
      pk::SkPath reversedPath;
      reversedPath.reverseAddPath(*it);
      reversedPath.setFillType(it->getFillType());
      AppendPath(&tempPath, reversedPath);
    }
  } else {
    for (const auto& extractedPath : extractedPaths) {
      AppendPath(&tempPath, extractedPath);
    }
  }
  tempPath.setFillType(fillType);
  if (!HasFinitePathData(tempPath)) {
    return TrimPathResult::Invalid;
  }
  *outPath = std::move(tempPath);
  return TrimPathResult::Path;
}

}  // namespace detail

bool BuildRectangleOutline(float centerX, float centerY, float width, float height,
                           const CornerRoundness& cornerRoundness, bool reversed,
                           PathGeometry* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  pk::SkPath skPath;
  if (!detail::BuildRectangleOutlineSkPath(centerX, centerY, width, height, cornerRoundness,
                                           reversed, &skPath)) {
    return false;
  }
  PathGeometry geometry;
  if (!detail::SkPathToPathGeometry(skPath, &geometry)) {
    return false;
  }
  outPath->clear();
  *outPath = std::move(geometry);
  return true;
}

bool BuildEllipseOutline(float centerX, float centerY, float width, float height, bool reversed,
                         PathGeometry* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  pk::SkPath skPath;
  if (!detail::BuildEllipseOutlineSkPath(centerX, centerY, width, height, reversed, &skPath)) {
    return false;
  }
  PathGeometry geometry;
  if (!detail::SkPathToPathGeometry(skPath, &geometry)) {
    return false;
  }
  outPath->clear();
  *outPath = std::move(geometry);
  return true;
}

bool MeasureTrimLength(const PathGeometry& path, float* outLength) {
  if (outLength == nullptr) {
    return false;
  }
  pk::SkPath skPath;
  if (!detail::PathGeometryToSkPath(path, &skPath)) {
    return false;
  }
  return detail::MeasureSkPathLength(skPath, outLength);
}

TrimPathResult TrimPathByLength(const PathGeometry& path, float start, float end,
                                PathGeometry* outPath) {
  if (outPath == nullptr) {
    return TrimPathResult::Invalid;
  }
  const auto rangeClass = ClassifyTrimRange(start, end);
  if (rangeClass == TrimRangeClass::Invalid) {
    return TrimPathResult::Invalid;
  }
  if (!ValidatePathGeometry(path)) {
    return TrimPathResult::Invalid;
  }
  if (rangeClass == TrimRangeClass::Unchanged) {
    return TrimPathResult::Unchanged;
  }
  pk::SkPath skPath;
  if (!detail::PathGeometryToSkPath(path, &skPath)) {
    return TrimPathResult::Invalid;
  }
  pk::SkPath trimmedPath;
  const auto result = detail::TrimSkPathByLength(skPath, start, end, &trimmedPath);
  if (result != TrimPathResult::Path && result != TrimPathResult::Empty) {
    return result;
  }
  PathGeometry geometry;
  if (!detail::SkPathToPathGeometry(trimmedPath, &geometry)) {
    return TrimPathResult::Invalid;
  }
  outPath->clear();
  *outPath = std::move(geometry);
  return result;
}

bool ReversePathGeometry(const PathGeometry& path, PathGeometry* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  pk::SkPath skPath;
  if (!detail::PathGeometryToSkPath(path, &skPath)) {
    return false;
  }
  const auto fillType = skPath.getFillType();
  pk::SkPath reversedPath;
  reversedPath.reverseAddPath(skPath);
  reversedPath.setFillType(fillType);
  PathGeometry geometry;
  if (!detail::SkPathToPathGeometry(reversedPath, &geometry)) {
    return false;
  }
  outPath->clear();
  *outPath = std::move(geometry);
  return true;
}

bool PlanContinuousTrim(const std::vector<float>& orderedLengths, float start, float end,
                        std::vector<TrimSlotPlan>* outSlots) {
  if (outSlots == nullptr) {
    return false;
  }
  if (!std::isfinite(start) || !std::isfinite(end)) {
    return false;
  }
  for (const float length : orderedLengths) {
    if (!std::isfinite(length) || length < 0.0f) {
      return false;
    }
  }

  float trimStart = start;
  float trimEnd = end;
  const bool reversed = trimEnd < trimStart;
  if (reversed) {
    trimStart = 1.0f - trimStart;
    trimEnd = 1.0f - trimEnd;
    if (!std::isfinite(trimStart) || !std::isfinite(trimEnd)) {
      return false;
    }
  }
  const float shift = std::floor(trimStart);
  if (!std::isfinite(shift)) {
    return false;
  }
  trimStart -= shift;
  trimEnd -= shift;
  if (!std::isfinite(trimStart) || !std::isfinite(trimEnd)) {
    return false;
  }

  const size_t shapeCount = orderedLengths.size();
  float totalLength = 0;
  for (size_t i = 0; i < shapeCount; ++i) {
    const size_t index = reversed ? (shapeCount - 1 - i) : i;
    const float length = orderedLengths[index];
    if (length <= 0.0f) {
      continue;
    }
    totalLength += length;
    if (!std::isfinite(totalLength)) {
      return false;
    }
  }

  std::vector<TrimSlotPlan> slots(shapeCount);
  if (totalLength <= 0) {
    *outSlots = std::move(slots);
    return true;
  }

  const float trimStartLength = trimStart * totalLength;
  const float trimEndLength = trimEnd * totalLength;
  if (!std::isfinite(trimStartLength) || !std::isfinite(trimEndLength)) {
    return false;
  }

  float addedLength = 0;
  for (size_t i = 0; i < shapeCount; ++i) {
    const size_t index = reversed ? (shapeCount - 1 - i) : i;
    const float shapeLength = orderedLengths[index];
    if (shapeLength <= 0.0f) {
      continue;
    }
    const float shapeStart = addedLength;
    const float shapeEnd = addedLength + shapeLength;
    if (!std::isfinite(shapeEnd)) {
      return false;
    }

    float localStart = 0;
    float localEnd = 0;
    bool hasSegment = false;

    if (trimEndLength <= totalLength) {
      if (trimStartLength < shapeEnd && trimEndLength > shapeStart) {
        localStart = std::max(0.0f, trimStartLength - shapeStart) / shapeLength;
        localEnd = std::min(shapeLength, trimEndLength - shapeStart) / shapeLength;
        hasSegment = true;
      }
    } else {
      const float seg1Start = trimStartLength;
      const float seg1End = totalLength;
      const float seg2Start = 0;
      const float seg2End = trimEndLength - totalLength;
      if (!std::isfinite(seg2End)) {
        return false;
      }
      const bool hasSeg1 = seg1Start < shapeEnd && seg1End > shapeStart;
      const bool hasSeg2 = seg2Start < shapeEnd && seg2End > shapeStart;

      if (hasSeg1 && hasSeg2) {
        localStart = std::max(0.0f, seg1Start - shapeStart) / shapeLength;
        localEnd = std::min(shapeLength, seg2End - shapeStart) / shapeLength + 1.0f;
        hasSegment = true;
      } else if (hasSeg1) {
        localStart = std::max(0.0f, seg1Start - shapeStart) / shapeLength;
        localEnd = std::min(shapeLength, seg1End - shapeStart) / shapeLength;
        hasSegment = true;
      } else if (hasSeg2) {
        localStart = std::max(0.0f, seg2Start - shapeStart) / shapeLength;
        localEnd = std::min(shapeLength, seg2End - shapeStart) / shapeLength;
        hasSegment = true;
      }
    }

    if (hasSegment) {
      if (!std::isfinite(localStart) || !std::isfinite(localEnd)) {
        return false;
      }
      TrimSlotPlan& slot = slots[index];
      slot.action = TrimSlotAction::Apply;
      slot.reverseInput = reversed;
      slot.localStart = localStart;
      slot.localEnd = localEnd;
    } else {
      slots[index].action = TrimSlotAction::Drop;
    }

    addedLength += shapeLength;
    if (!std::isfinite(addedLength)) {
      return false;
    }
  }

  *outSlots = std::move(slots);
  return true;
}

}  // namespace tgfx::evaluation
