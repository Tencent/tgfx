/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "ShapeContent.h"
#include <cmath>
#include "core/utils/StrokeUtils.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/PathEffect.h"
#include "tgfx/core/PathGeometry.h"

namespace tgfx {

namespace {

// Positive sentinel passed to the shared alignment planner so non-positive hairline strokes still
// resolve their alignment coverage and clip mode without changing the actual stroke width.
constexpr float HairlinePlanWidth = 1.0f;

}  // namespace

ShapeContent::ShapeContent(std::shared_ptr<Shape> shape, const LayerPaint* paint)
    : DrawContent(paint), shape(std::move(shape)),
      pathEffect(paint != nullptr ? paint->pathEffect : nullptr),
      strokeAlign(paint != nullptr ? paint->strokeAlign : StrokeAlign::Center) {
  // Build the effect-wrapped shape once at construction so its per-instance unique key stays
  // stable across frames. Rebuilding the EffectShape on every onDraw would invalidate the GPU
  // triangulation/texture caches downstream (StrokeShape's key is derived from the inner shape's
  // key), producing a cache miss for dashed strokes on every frame. pathEffect is stroke-only,
  // so skip the wrap on fill-only paints even if the caller mistakenly attached a pathEffect.
  if (pathEffect != nullptr && stroke != nullptr) {
    effectedShape = Shape::ApplyEffect(this->shape, pathEffect);
  }
}

const std::shared_ptr<Shape>& ShapeContent::drawShape() const {
  return effectedShape != nullptr ? effectedShape : shape;
}

Rect ShapeContent::getBounds(bool includeUnpaintedGeometry) const {
  if (isExcluded(includeUnpaintedGeometry)) {
    return Rect::MakeEmpty();
  }
  auto bounds = onGetBounds();
  if (!stroke) {
    return bounds;
  }
  StrokeAlignmentPlan plan = {};
  if (!resolveStrokePlan(&plan)) {
    return bounds;
  }
  Stroke expanded = {};
  if (!resolveExpandedStroke(plan, &expanded)) {
    return bounds;
  }
  switch (plan.coverage) {
    case StrokeCoverageOp::None:
      ApplyStrokeToBounds(expanded, &bounds, Matrix::I(), true);
      break;
    case StrokeCoverageOp::DifferenceOriginal:
      ApplyStrokeToBounds(expanded, &bounds, Matrix::I(), true);
      break;
    case StrokeCoverageOp::IntersectOriginal: {
      ApplyStrokeToBounds(expanded, &bounds, Matrix::I(), true);
      auto clipBounds = shape->getBounds();
      if (!bounds.intersect(clipBounds)) {
        bounds.setEmpty();
      }
      break;
    }
  }
  return bounds;
}

Rect ShapeContent::getTightBounds(const Matrix& matrix, bool includeUnpaintedGeometry) const {
  if (isExcluded(includeUnpaintedGeometry)) {
    return Rect::MakeEmpty();
  }
  if (!stroke) {
    auto originalPath = shape->getPath();
    originalPath.transform(matrix);
    return originalPath.getBounds();
  }
  StrokeAlignmentPlan plan = {};
  if (!resolveStrokePlan(&plan) || plan.coverage == StrokeCoverageOp::IntersectOriginal) {
    auto originalPath = shape->getPath();
    originalPath.transform(matrix);
    return originalPath.getBounds();
  }
  auto strokedPath = getStrokedPath(plan);
  strokedPath.transform(matrix);
  return strokedPath.getBounds();
}

bool ShapeContent::hitTestPoint(float localX, float localY, bool includeUnpaintedGeometry) const {
  if (isHiddenFromHitTest(includeUnpaintedGeometry)) {
    return false;
  }
  if (!stroke) {
    return shape->getPath().contains(localX, localY);
  }
  StrokeAlignmentPlan plan = {};
  if (!resolveStrokePlan(&plan)) {
    return false;
  }
  if (!getStrokedPath(plan).contains(localX, localY)) {
    return false;
  }
  switch (plan.coverage) {
    case StrokeCoverageOp::None:
      return true;
    case StrokeCoverageOp::IntersectOriginal:
      return shape->getPath().contains(localX, localY);
    case StrokeCoverageOp::DifferenceOriginal:
      return !shape->getPath().contains(localX, localY);
  }
  return false;
}

Rect ShapeContent::onGetBounds() const {
  return shape->getBounds();
}

void ShapeContent::onDraw(Canvas* canvas, const Paint& paint) const {
  StrokeAlignmentPlan plan = {};
  if (stroke != nullptr && !resolveStrokePlan(&plan)) {
    return;
  }
  if (stroke != nullptr && plan.clipMode != StrokeClipMode::None) {
    auto expanded = getExpandedStrokeShape(plan);
    if (expanded == nullptr) {
      return;
    }
    AutoCanvasRestore autoRestore(canvas);
    canvas->clipPath(getAlignmentClipPath(plan), paint.isAntiAlias());
    Paint fillPaint = paint;
    fillPaint.setStyle(PaintStyle::Fill);
    canvas->drawShape(expanded, fillPaint);
    return;
  }
  canvas->drawShape(drawShape(), paint);
}

bool ShapeContent::onHasSameGeometry(const GeometryContent* other) const {
  const auto* otherShape = static_cast<const ShapeContent*>(other);
  if (shape != otherShape->shape) {
    return false;
  }
  if (pathEffect != otherShape->pathEffect) {
    return false;
  }
  return strokeAlign == otherShape->strokeAlign;
}

bool ShapeContent::resolveStrokePlan(StrokeAlignmentPlan* outPlan) const {
  if (stroke == nullptr || outPlan == nullptr || !std::isfinite(stroke->width)) {
    return false;
  }
  const auto planWidth = stroke->width > 0.0f ? stroke->width : HairlinePlanWidth;
  return PlanStrokeAlignment(planWidth, strokeAlign, outPlan);
}

bool ShapeContent::resolveExpandedStroke(const StrokeAlignmentPlan& plan, Stroke* outStroke) const {
  if (stroke == nullptr || outStroke == nullptr || !std::isfinite(stroke->width) ||
      !(plan.widthScale > 0.0f)) {
    return false;
  }
  Stroke expanded = *stroke;
  if (stroke->width > 0.0f) {
    expanded.width = stroke->width * plan.widthScale;
    if (!std::isfinite(expanded.width) || !(expanded.width > 0.0f)) {
      return false;
    }
  }
  *outStroke = expanded;
  return true;
}

Path ShapeContent::getAlignmentClipPath(const StrokeAlignmentPlan& plan) const {
  if (plan.clipMode == StrokeClipMode::None) {
    return {};
  }
  auto clipPath = shape->getPath();
  if (plan.clipMode == StrokeClipMode::ClipInverseOriginal) {
    clipPath.toggleInverseFillType();
  }
  return clipPath;
}

std::shared_ptr<Shape> ShapeContent::getExpandedStrokeShape(const StrokeAlignmentPlan& plan) const {
  Stroke expanded = {};
  if (!resolveExpandedStroke(plan, &expanded)) {
    return nullptr;
  }
  return Shape::ApplyStroke(drawShape(), &expanded);
}

Path ShapeContent::getStrokedPath(const StrokeAlignmentPlan& plan) const {
  Stroke expanded = {};
  if (!resolveExpandedStroke(plan, &expanded)) {
    return {};
  }
  auto path = shape->getPath();
  if (pathEffect != nullptr) {
    // A rejected filter leaves the path unchanged, matching EffectShape::onGetPath.
    pathEffect->filterPath(&path);
  }
  expanded.applyToPath(&path);
  return path;
}

}  // namespace tgfx
