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

#include "MatrixContent.h"
#include "core/utils/Types.h"
#include "tgfx/core/Canvas.h"

namespace tgfx {

MatrixContent::MatrixContent(std::unique_ptr<GeometryContent> content, const Matrix& matrix)
    : content(std::move(content)), matrix(matrix) {
}

Rect MatrixContent::getBounds(bool includeUnpaintedGeometry) const {
  return matrix.mapRect(content->getBounds(includeUnpaintedGeometry));
}

Rect MatrixContent::getTightBounds(const Matrix& parentMatrix,
                                   bool includeUnpaintedGeometry) const {
  auto combinedMatrix = matrix;
  combinedMatrix.postConcat(parentMatrix);
  return content->getTightBounds(combinedMatrix, includeUnpaintedGeometry);
}

Rect MatrixContent::getGeometryTightBounds(const Matrix& parentMatrix,
                                           bool includeUnpaintedGeometry) const {
  auto combinedMatrix = matrix;
  combinedMatrix.postConcat(parentMatrix);
  return content->getGeometryTightBounds(combinedMatrix, includeUnpaintedGeometry);
}

bool MatrixContent::hitTestPoint(float localX, float localY, bool includeUnpaintedGeometry) const {
  Matrix inverse = Matrix::I();
  if (!matrix.invert(&inverse)) {
    return false;
  }
  auto localPoint = inverse.mapXY(localX, localY);
  return content->hitTestPoint(localPoint.x, localPoint.y, includeUnpaintedGeometry);
}

bool MatrixContent::drawDefault(Canvas* canvas, float alpha, bool antiAlias) const {
  AutoCanvasRestore autoRestore(canvas);
  canvas->concat(matrix);
  return content->drawDefault(canvas, alpha, antiAlias);
}

void MatrixContent::drawForeground(Canvas* canvas, float alpha, bool antiAlias) const {
  AutoCanvasRestore autoRestore(canvas);
  canvas->concat(matrix);
  content->drawForeground(canvas, alpha, antiAlias);
}

void MatrixContent::drawContourInternal(Canvas* canvas, bool antiAlias,
                                        bool includeUnpaintedGeometry) const {
  AutoCanvasRestore autoRestore(canvas);
  canvas->concat(matrix);
  content->drawContour(canvas, antiAlias, includeUnpaintedGeometry);
}

bool MatrixContent::contourEqualsOpaqueContent(bool includeUnpaintedGeometry) const {
  return content->contourEqualsOpaqueContent(includeUnpaintedGeometry);
}

bool MatrixContent::hasBlendMode() const {
  return content->hasBlendMode();
}

bool MatrixContent::hasPaint() const {
  return content->hasPaint();
}

bool MatrixContent::hasSameGeometry(const GeometryContent* other) const {
  if (other == nullptr || Types::Get(this) != Types::Get(other)) {
    return false;
  }
  auto otherMatrix = static_cast<const MatrixContent*>(other);
  return matrix == otherMatrix->matrix && content->hasSameGeometry(otherMatrix->content.get());
}

const std::shared_ptr<Shader>& MatrixContent::getShader() const {
  return content->getShader();
}

void MatrixContent::collectGeometryInternal(GeometryCollector& collector,
                                            const Matrix& parentMatrix) const {
  auto combinedMatrix = matrix;
  combinedMatrix.postConcat(parentMatrix);
  content->collectGeometry(collector, combinedMatrix);
}

}  // namespace tgfx
