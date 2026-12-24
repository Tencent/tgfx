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
#include <cmath>
#include <cstddef>
#include <utility>
#include "PathKitBridge.h"
#include "core/PathRef.h"
#include "core/utils/StrokeUtils.h"
#include "tgfx/core/PathEffect.h"
#include "tgfx/core/Stroke.h"
#include "vector/PathAlgorithms.h"

namespace tgfx {

namespace {

bool ToPathStrokeAlign(StrokeAlign align, tgfx::evaluation::StrokeAlignMode* outMode) {
  if (outMode == nullptr) {
    return false;
  }
  switch (align) {
    case StrokeAlign::Center:
      *outMode = tgfx::evaluation::StrokeAlignMode::Center;
      return true;
    case StrokeAlign::Inside:
      *outMode = tgfx::evaluation::StrokeAlignMode::Inside;
      return true;
    case StrokeAlign::Outside:
      *outMode = tgfx::evaluation::StrokeAlignMode::Outside;
      return true;
  }
  return false;
}

bool FromPathCoverage(tgfx::evaluation::StrokeCoverageOp coverage, StrokeCoverageOp* outCoverage) {
  if (outCoverage == nullptr) {
    return false;
  }
  switch (coverage) {
    case tgfx::evaluation::StrokeCoverageOp::None:
      *outCoverage = StrokeCoverageOp::None;
      return true;
    case tgfx::evaluation::StrokeCoverageOp::IntersectOriginal:
      *outCoverage = StrokeCoverageOp::IntersectOriginal;
      return true;
    case tgfx::evaluation::StrokeCoverageOp::DifferenceOriginal:
      *outCoverage = StrokeCoverageOp::DifferenceOriginal;
      return true;
  }
  return false;
}

bool FromPathClipMode(tgfx::evaluation::StrokeClipMode clipMode, StrokeClipMode* outClipMode) {
  if (outClipMode == nullptr) {
    return false;
  }
  switch (clipMode) {
    case tgfx::evaluation::StrokeClipMode::None:
      *outClipMode = StrokeClipMode::None;
      return true;
    case tgfx::evaluation::StrokeClipMode::ClipOriginal:
      *outClipMode = StrokeClipMode::ClipOriginal;
      return true;
    case tgfx::evaluation::StrokeClipMode::ClipInverseOriginal:
      *outClipMode = StrokeClipMode::ClipInverseOriginal;
      return true;
  }
  return false;
}

}  // namespace

bool MakeRectangleOutline(const Point& center, const Size& size,
                          const std::array<float, 4>& cornerRoundness, bool reversed,
                          Path* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  pk::SkPath skPath;
  if (!tgfx::evaluation::detail::BuildRectangleOutlineSkPath(
          center.x, center.y, size.width, size.height, cornerRoundness, reversed, &skPath)) {
    return false;
  }
  PathRef::WriteAccess(*outPath) = skPath;
  PathRef::UpdateShapeInfo(*outPath);
  return true;
}

bool ResolveEllipseExtent(const Size& size, Size* outSize) {
  if (outSize == nullptr) {
    return false;
  }
  tgfx::evaluation::EllipseExtent extent = {};
  if (!tgfx::evaluation::ResolveEllipseExtent(size.width, size.height, &extent)) {
    return false;
  }
  *outSize = Size::Make(extent.width, extent.height);
  return true;
}

bool MakeEllipseOutline(const Point& center, const Size& size, bool reversed, Path* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  pk::SkPath skPath;
  if (!tgfx::evaluation::detail::BuildEllipseOutlineSkPath(center.x, center.y, size.width,
                                                           size.height, reversed, &skPath)) {
    return false;
  }
  PathRef::WriteAccess(*outPath) = skPath;
  return true;
}

bool PlanStrokeAlignment(float strokeWidth, StrokeAlign align, StrokeAlignmentPlan* outPlan) {
  if (outPlan == nullptr) {
    return false;
  }
  tgfx::evaluation::StrokeAlignMode mode = tgfx::evaluation::StrokeAlignMode::Center;
  if (!ToPathStrokeAlign(align, &mode)) {
    return false;
  }
  tgfx::evaluation::StrokeAlignmentPlan plan = {};
  if (!tgfx::evaluation::PlanStrokeAlignment(strokeWidth, mode, &plan)) {
    return false;
  }
  StrokeCoverageOp coverage = StrokeCoverageOp::None;
  StrokeClipMode clipMode = StrokeClipMode::None;
  if (!FromPathCoverage(plan.coverage, &coverage) || !FromPathClipMode(plan.clipMode, &clipMode)) {
    return false;
  }
  outPlan->widthScale = plan.widthScale;
  outPlan->coverage = coverage;
  outPlan->clipMode = clipMode;
  return true;
}

StrokeCoverageResult BuildStrokeCoveragePath(const Stroke& stroke, const Path& originalPath,
                                             const PathEffect* pathEffect, StrokeAlign align,
                                             Path* outPath) {
  if (outPath == nullptr) {
    return StrokeCoverageResult::Failed;
  }
  StrokeAlignmentPlan plan = {};
  if (!PlanStrokeAlignment(stroke.width, align, &plan)) {
    return StrokeCoverageResult::Failed;
  }
  if (!(plan.widthScale > 0.0f)) {
    return StrokeCoverageResult::Empty;
  }
  if (originalPath.isEmpty()) {
    return StrokeCoverageResult::Empty;
  }
  Path source = originalPath;
  if (pathEffect != nullptr) {
    if (!pathEffect->filterPath(&source)) {
      return StrokeCoverageResult::Failed;
    }
    if (source.isEmpty()) {
      return StrokeCoverageResult::Empty;
    }
  }
  Stroke expandedStroke = stroke;
  expandedStroke.width = stroke.width * plan.widthScale;
  if (!std::isfinite(expandedStroke.width) || !(expandedStroke.width > 0.0f)) {
    return StrokeCoverageResult::Failed;
  }
  if (IsHairlineStroke(expandedStroke)) {
    expandedStroke.width = 1.0f;
  }
  Path coverage = source;
  if (!expandedStroke.applyToPath(&coverage, 1.0f)) {
    return StrokeCoverageResult::Failed;
  }
  if (coverage.isEmpty()) {
    return StrokeCoverageResult::Empty;
  }
  switch (plan.coverage) {
    case StrokeCoverageOp::None:
      break;
    case StrokeCoverageOp::IntersectOriginal:
      if (!coverage.addPath(originalPath, PathOp::Intersect)) {
        return StrokeCoverageResult::Failed;
      }
      break;
    case StrokeCoverageOp::DifferenceOriginal:
      if (!coverage.addPath(originalPath, PathOp::Difference)) {
        return StrokeCoverageResult::Failed;
      }
      break;
  }
  if (coverage.isEmpty()) {
    return StrokeCoverageResult::Empty;
  }
  coverage.setFillType(PathFillType::EvenOdd);
  *outPath = std::move(coverage);
  return StrokeCoverageResult::Built;
}

bool NormalizeRRectRadii(const Rect& sortedBounds, const std::array<Point, 4>& radii,
                         std::array<Point, 4>* outRadii) {
  if (outRadii == nullptr) {
    return false;
  }
  const tgfx::evaluation::PathBounds bounds = {sortedBounds.left, sortedBounds.top,
                                               sortedBounds.right, sortedBounds.bottom};
  tgfx::evaluation::CornerRadii inputRadii = {};
  for (size_t i = 0; i < radii.size(); ++i) {
    inputRadii[i] = {radii[i].x, radii[i].y};
  }
  tgfx::evaluation::CornerRadii normalizedRadii = {};
  if (!tgfx::evaluation::NormalizeRRectRadii(bounds, inputRadii, &normalizedRadii)) {
    return false;
  }
  std::array<Point, 4> normalized = {};
  for (size_t i = 0; i < normalized.size(); ++i) {
    normalized[i] = Point::Make(normalizedRadii[i].x, normalizedRadii[i].y);
  }
  *outRadii = normalized;
  return true;
}

bool MakePathFromVectorGeometry(const evaluation::PathGeometry& geometry, Path* outPath) {
  if (outPath == nullptr) {
    return false;
  }
  pk::SkPath skPath = {};
  if (!tgfx::evaluation::detail::PathGeometryToSkPath(geometry, &skPath)) {
    return false;
  }
  Path path = {};
  PathRef::WriteAccess(path) = std::move(skPath);
  *outPath = std::move(path);
  return true;
}

bool MakeVectorGeometryFromPath(const Path& path, evaluation::PathGeometry* outGeometry) {
  if (outGeometry == nullptr) {
    return false;
  }
  evaluation::PathGeometry geometry = {};
  if (!tgfx::evaluation::detail::SkPathToPathGeometry(PathRef::ReadAccess(path), &geometry)) {
    return false;
  }
  *outGeometry = std::move(geometry);
  return true;
}

}  // namespace tgfx
