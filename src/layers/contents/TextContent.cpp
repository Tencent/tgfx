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

#include "TextContent.h"
#include "core/utils/StrokeUtils.h"
#include "tgfx/core/Shape.h"

namespace tgfx {

TextContent::TextContent(std::shared_ptr<TextBlob> textBlob, const Point& offset,
                         const LayerPaint* paint)
    : DrawContent(paint), textBlob(std::move(textBlob)), offset(offset) {
}

Rect TextContent::onGetBounds() const {
  return textBlob->getBounds().makeOffset(offset.x, offset.y);
}

Rect TextContent::getTightBounds(const Matrix& matrix, bool includeUnpaintedGeometry) const {
  if (isExcluded(includeUnpaintedGeometry)) {
    return Rect::MakeEmpty();
  }
  auto combinedMatrix = Matrix::MakeTrans(offset.x, offset.y);
  combinedMatrix.postConcat(matrix);
  return textBlob->getTightBounds(&combinedMatrix);
}

Rect TextContent::getGeometryTightBounds(const Matrix& matrix,
                                         bool includeUnpaintedGeometry) const {
  auto bounds = getTightBounds(matrix, includeUnpaintedGeometry);
  if (isExcluded(includeUnpaintedGeometry) || stroke == nullptr) {
    return bounds;
  }
  auto combinedMatrix = Matrix::MakeTrans(offset.x, offset.y);
  combinedMatrix.postConcat(matrix);
  auto strokeBounds = textBlob->getTightBounds();
  ApplyStrokeToBounds(*stroke, &strokeBounds, Matrix::I(), true);
  strokeBounds = combinedMatrix.mapRect(strokeBounds);
  bounds.join(strokeBounds);
  return bounds;
}

bool TextContent::hitTestPoint(float localX, float localY, bool includeUnpaintedGeometry) const {
  if (isHiddenFromHitTest(includeUnpaintedGeometry)) {
    return false;
  }
  auto localPoint = Point::Make(localX - offset.x, localY - offset.y);
  return textBlob->hitTestPoint(localPoint.x, localPoint.y, stroke.get());
}

void TextContent::onDraw(Canvas* canvas, const Paint& paint) const {
  canvas->drawTextBlob(textBlob, offset.x, offset.y, paint);
}

bool TextContent::onHasSameGeometry(const GeometryContent* other) const {
  auto* otherText = static_cast<const TextContent*>(other);
  return textBlob == otherText->textBlob && offset == otherText->offset;
}

void TextContent::collectGeometryInternal(GeometryCollector& collector,
                                          const Matrix& matrix) const {
  if (textBlob == nullptr) {
    collector.reject();
    return;
  }
  for (auto run : *textBlob) {
    if (!(run.font.hasOutlines() && !run.font.hasColor())) {
      collector.reject();
      return;
    }
  }
  auto shape = Shape::MakeFrom(textBlob);
  if (shape == nullptr) {
    collector.reject();
    return;
  }
  auto combinedMatrix = Matrix::MakeTrans(offset.x, offset.y);
  combinedMatrix.postConcat(matrix);
  collector.addShape(shape->getPath(), combinedMatrix, stroke.get(), StrokeAlign::Center,
                     getShader());
}

}  // namespace tgfx
