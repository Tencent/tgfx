/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "layers/GeometryCollector.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

/**
 * LayerContent is the base class for all drawable layer contents. It provides a unified interface
 * for rendering geometries with their fill styles.
 */
class LayerContent {
 public:
  virtual ~LayerContent() = default;

  /**
   * Returns the bounds of the content. A geometry no paint captured belongs to the layer's
   * geometry rather than to its painted content, so each query states whether it takes part.
   */
  virtual Rect getBounds(bool includeUnpaintedGeometry) const = 0;

  /**
   * Returns the tight bounds of the content mapped by Matrix. As with getBounds(), the geometries
   * no paint captured take part only when the query asks for them.
   */
  virtual Rect getTightBounds(const Matrix& matrix, bool includeUnpaintedGeometry) const = 0;

  /**
   * Returns the tight bounds used to clamp a Geometry style's raster source. This matches
   * getTightBounds(), except content whose public tight bounds exclude painted strokes can expand
   * them here without changing layer bounds.
   */
  virtual Rect getGeometryTightBounds(const Matrix& matrix, bool includeUnpaintedGeometry) const {
    return getTightBounds(matrix, includeUnpaintedGeometry);
  }

  /**
   * Checks if the layer content overlaps or intersects with the specified point (localX, localY).
   * The localX and localY coordinates are in the layer's local coordinate space. This method
   * performs precise hit testing on the actual shape of the layer content. A geometry no paint
   * captured hits only when includeUnpaintedGeometry asks for it; painters answer the rest.
   */
  virtual bool hitTestPoint(float localX, float localY, bool includeUnpaintedGeometry) const = 0;

  /**
   * Draws the contour of the content to the specified canvas. Unlike the rendered content, the
   * contour keeps the painters whose alpha is 0. The geometries no paint captured are drawn only
   * when the query includes them, since a query that excludes them describes what content paints.
   */
  void drawContour(Canvas* canvas, bool antiAlias, bool includeUnpaintedGeometry) const {
    drawContourInternal(canvas, antiAlias, includeUnpaintedGeometry);
  }

  /**
   * Collects the optical base geometry of the content in layer coordinates. The matrix is the
   * transform accumulated by enclosing content wrappers.
   */
  void collectGeometry(GeometryCollector& collector, const Matrix& matrix) const {
    collectGeometryInternal(collector, matrix);
  }

  /**
   * Returns true when the contour covers exactly what the content draws under the same query. A
   * bare entry is covered by neither side when the query excludes it, and by the contour only when
   * it includes it, so the answer holds only for a drawContour() given the same flag.
   */
  virtual bool contourEqualsOpaqueContent(bool includeUnpaintedGeometry) const = 0;

  /**
   * Returns whether every pixel the content paints is fully opaque: each painted entry draws an
   * opaque color or opaque shader with SrcOver. Entries no paint captured and painters with alpha 0
   * paint nothing and do not count. Edge coverage is not measured: antialiased edges count as
   * opaque, which can hide up to one pixel of a background style along them.
   */
  virtual bool isFullyOpaque() const {
    return false;
  }

  /**
   * Returns true if any part of the content uses a blend mode other than SrcOver.
   */
  virtual bool hasBlendMode() const {
    return false;
  }

  /**
   * Draws the default content of the layer (content below children) to the specified canvas.
   * Returns true if the content has foreground graphics that should be drawn above children
   * by calling drawForeground().
   */
  virtual bool drawDefault(Canvas* canvas, float alpha, bool antiAlias) const = 0;

  /**
   * Draws the foreground content of the layer (content above children) to the specified canvas.
   * This method should only be called if drawDefault() returned true.
   */
  virtual void drawForeground(Canvas* canvas, float alpha, bool antiAlias) const = 0;

 protected:
  /**
   * Draws the contour. A content that holds several painters forwards to them through this channel.
   */
  virtual void drawContourInternal(Canvas* canvas, bool antiAlias,
                                   bool includeUnpaintedGeometry) const = 0;

  virtual void collectGeometryInternal(GeometryCollector& collector, const Matrix&) const {
    collector.reject();
  }

  enum class Type {
    Rect,
    RRect,
    Path,
    Shape,
    Text,
    Compose,
    Rects,
    RRects,
    Matrix,
    Mesh,
  };

  /**
   * Returns the type of this content.
   */
  virtual Type type() const = 0;

  friend class Types;
};

}  // namespace tgfx
