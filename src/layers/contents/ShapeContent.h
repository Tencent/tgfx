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

#pragma once

#include "layers/contents/DrawContent.h"
#include "tgfx/core/Shape.h"
#include "tgfx/layers/StrokeAlign.h"

namespace tgfx {

struct StrokeAlignmentPlan;

class ShapeContent : public DrawContent {
 public:
  ShapeContent(std::shared_ptr<Shape> shape, const LayerPaint* paint);

  Rect getBounds(bool includeUnpaintedGeometry) const override;
  Rect getTightBounds(const Matrix& matrix, bool includeUnpaintedGeometry) const override;
  bool hitTestPoint(float localX, float localY, bool includeUnpaintedGeometry) const override;

  // Always the original user geometry, without any path effect or stroke expansion applied. The
  // path effect (e.g. dash) and stroke alignment are stored separately and applied at draw time.
  std::shared_ptr<Shape> shape = nullptr;
  std::shared_ptr<PathEffect> pathEffect = nullptr;
  StrokeAlign strokeAlign = StrokeAlign::Center;

 protected:
  Type type() const override {
    return Type::Shape;
  }

  Rect onGetBounds() const override;
  void onDraw(Canvas* canvas, const Paint& paint) const override;
  bool onHasSameGeometry(const GeometryContent* other) const override;

 private:
  // Cached `Shape::ApplyEffect(shape, pathEffect)` result when `pathEffect != nullptr`. Reused
  // across frames so the resulting EffectShape keeps a stable per-instance unique key and the GPU
  // triangulation/texture caches for the dashed geometry stay warm. Left null when `pathEffect`
  // is null (the raw `shape` is used directly).
  std::shared_ptr<Shape> effectedShape = nullptr;

  // Returns `effectedShape` when path effect is active, otherwise the raw `shape`. Used by both
  // the draw path and the expanded-stroke helper to share the same effect instance.
  const std::shared_ptr<Shape>& drawShape() const;

  // Resolves the shared alignment plan. Finite non-positive widths use a positive sentinel width
  // only to select the plan's coverage and clip mode while the stroke keeps its actual non-positive
  // width as a hairline. False when there is no stroke, the width is not finite, or the plan
  // rejects the alignment.
  bool resolveStrokePlan(StrokeAlignmentPlan* outPlan) const;

  // Derives the stroke width from the shared plan. Positive widths are multiplied by
  // plan.widthScale; non-positive hairline widths keep their actual width. False when `stroke` is
  // null, the width is not finite, `plan.widthScale` is not positive, or the expanded width is not
  // finite/positive.
  bool resolveExpandedStroke(const StrokeAlignmentPlan& plan, Stroke* outStroke) const;

  // Path used as clip mask for the shared plan's clip mode. `shape`'s Path is cached internally by
  // Shape, so this is cheap to recompute.
  Path getAlignmentClipPath(const StrokeAlignmentPlan& plan) const;

  // Stroke shape rasterized with the shared plan's expanded width for clip-based alignment.
  std::shared_ptr<Shape> getExpandedStrokeShape(const StrokeAlignmentPlan& plan) const;

  // Path form of the stroke used by bounds/hit-test queries: the path effect is applied first,
  // then the plan's stroke width. Non-positive hairline widths leave the effect-filtered path
  // unstroked. Empty when the expanded stroke cannot be built, so hit tests do not fall back to
  // the original path. Combining with the original path (intersect / difference) is decided by the
  // shared plan's coverage.
  Path getStrokedPath(const StrokeAlignmentPlan& plan) const;
};

}  // namespace tgfx
