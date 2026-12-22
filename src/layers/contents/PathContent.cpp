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

#include "PathContent.h"
#include "core/utils/Log.h"
#include "core/utils/StrokeUtils.h"

namespace tgfx {

PathContent::PathContent(Path path, const LayerPaint* paint)
    : DrawContent(paint), path(std::move(path)) {
  // PathContent does not consume strokeAlign or pathEffect. Complex stroke styles must be routed
  // to ShapeContent by LayerRecorder. Keep this predicate in sync with
  // LayerRecorder::ComplexStrokeStyle.
  DEBUG_ASSERT(paint == nullptr || paint->style != PaintStyle::Stroke ||
               (paint->strokeAlign == StrokeAlign::Center && paint->pathEffect == nullptr));
}

Rect PathContent::getBounds(bool includeUnpaintedGeometry) const {
  if (isExcluded(includeUnpaintedGeometry)) {
    return Rect::MakeEmpty();
  }
  auto bounds = onGetBounds();
  if (stroke) {
    // Path may contain sharp corners, so we need to apply miter limit to the bounds.
    ApplyStrokeToBounds(*stroke, &bounds, Matrix::I(), true);
  }
  return bounds;
}

Rect PathContent::getTightBounds(const Matrix& matrix, bool includeUnpaintedGeometry) const {
  if (isExcluded(includeUnpaintedGeometry)) {
    return Rect::MakeEmpty();
  }
  auto strokedPath = getFilledPath();
  strokedPath.transform(matrix);
  return strokedPath.getBounds();
}

bool PathContent::hitTestPoint(float localX, float localY, bool includeUnpaintedGeometry) const {
  if (isHiddenFromHitTest(includeUnpaintedGeometry)) {
    return false;
  }
  return getFilledPath().contains(localX, localY);
}

Rect PathContent::onGetBounds() const {
  return path.getBounds();
}

void PathContent::onDraw(Canvas* canvas, const Paint& paint) const {
  canvas->drawPath(path, paint);
}

bool PathContent::onHasSameGeometry(const GeometryContent* other) const {
  return path == static_cast<const PathContent*>(other)->path;
}

Path PathContent::getFilledPath() const {
  Path result = path;
  if (stroke) {
    stroke->applyToPath(&result);
  }
  return result;
}

void PathContent::collectGeometryInternal(GeometryCollector& collector,
                                          const Matrix& matrix) const {
  collector.addShape(path, matrix, stroke.get(), StrokeAlign::Center, getShader());
}

}  // namespace tgfx
