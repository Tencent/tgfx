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

#include "layers/contents/GeometryContent.h"
#include "tgfx/core/Matrix.h"

namespace tgfx {

/**
 * MatrixContent wraps a GeometryContent and applies a transformation matrix during drawing.
 */
class MatrixContent : public GeometryContent {
 public:
  MatrixContent(std::unique_ptr<GeometryContent> content, const Matrix& matrix);

  Rect getBounds(bool includeUnpaintedGeometry) const override;
  Rect getTightBounds(const Matrix& matrix, bool includeUnpaintedGeometry) const override;
  Rect getGeometryTightBounds(const Matrix& matrix, bool includeUnpaintedGeometry) const override;
  bool hitTestPoint(float localX, float localY, bool includeUnpaintedGeometry) const override;
  bool drawDefault(Canvas* canvas, float alpha, bool antiAlias) const override;
  void drawForeground(Canvas* canvas, float alpha, bool antiAlias) const override;
  bool contourEqualsOpaqueContent(bool includeUnpaintedGeometry) const override;
  bool isFullyOpaque() const override {
    return content->isFullyOpaque();
  }
  bool hasBlendMode() const override;
  bool hasPaint() const override;
  bool hasSameGeometry(const GeometryContent* other) const override;
  const std::shared_ptr<Shader>& getShader() const override;

  std::unique_ptr<GeometryContent> content = nullptr;
  Matrix matrix = Matrix::I();

 protected:
  void drawContourInternal(Canvas* canvas, bool antiAlias,
                           bool includeUnpaintedGeometry) const override;

  void collectGeometryInternal(GeometryCollector& collector, const Matrix& matrix) const override;

  Type type() const override {
    return Type::Matrix;
  }
};

}  // namespace tgfx
